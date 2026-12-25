// SPDX-License-Identifier: AGPL-3.0-only
// pchat.agent.stdio_bridge -- Pure C++26 cross-platform bidirectional stdio
// subprocess bridge (POSIX fork/pipe/poll & Win32 CreatePipe/CreateProcessA)
// hosting live Model Context Protocol (MCP) and Language Server Protocol
// (LSP 3.17) servers over JSON-RPC 2.0 Content-Length or NDJSON framing.
module;
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
#if !defined(__EMSCRIPTEN__) && !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#endif

export module pchat.agent.stdio_bridge;

import std;
import pchat.core.json;
import pchat.agent.protocols;

export namespace pchat::agent::stdio_bridge {

enum class framing_mode : std::uint8_t {
  content_length = 0,  // LSP 3.17 & standard Content-Length framing
  ndjson = 1,          // Newline-delimited JSON-RPC (MCP 2025 stdio)
};

class stdio_jsonrpc_client {
 public:
  explicit stdio_jsonrpc_client(framing_mode mode = framing_mode::content_length) : mode_(mode) {}
  ~stdio_jsonrpc_client() { close(); }

  stdio_jsonrpc_client(const stdio_jsonrpc_client &) = delete;
  stdio_jsonrpc_client &operator=(const stdio_jsonrpc_client &) = delete;

  bool spawn(const std::vector<std::string> &argv) {
    close();
    if (argv.empty() || argv[0].empty()) {
      last_error_ = "empty argv";
      return false;
    }
#if defined(__EMSCRIPTEN__) || (defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    last_error_ = "subprocess stdio bridge disabled on iOS/WebAssembly; use AgyRemote or SSH";
    return false;
#elif defined(_WIN32)
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE child_stdin_r = nullptr, child_stdin_w = nullptr;
    HANDLE child_stdout_r = nullptr, child_stdout_w = nullptr;
    if (!::CreatePipe(&child_stdin_r, &child_stdin_w, &sa, 0) ||
        !::CreatePipe(&child_stdout_r, &child_stdout_w, &sa, 0)) {
      last_error_ = "CreatePipe failed";
      return false;
    }
    ::SetHandleInformation(child_stdin_w, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(child_stdout_r, HANDLE_FLAG_INHERIT, 0);

    std::string cmdline;
    for (std::size_t i = 0; i < argv.size(); ++i) {
      if (i > 0)
        cmdline.push_back(' ');
      const auto &a = argv[i];
      const bool need_q = a.empty() || a.find_first_of(" \t\n\v\"") != std::string::npos;
      if (!need_q) {
        cmdline += a;
        continue;
      }
      cmdline.push_back('"');
      std::size_t backslashes = 0;
      for (char ch : a) {
        if (ch == '\\') {
          ++backslashes;
        } else if (ch == '"') {
          cmdline.append(backslashes * 2 + 1, '\\');
          cmdline.push_back('"');
          backslashes = 0;
        } else {
          cmdline.append(backslashes, '\\');
          cmdline.push_back(ch);
          backslashes = 0;
        }
      }
      cmdline.append(backslashes * 2, '\\');
      cmdline.push_back('"');
    }

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = child_stdin_r;
    si.hStdOutput = child_stdout_w;
    si.hStdError = ::GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};

    std::vector<char> mutable_cmd(cmdline.begin(), cmdline.end());
    mutable_cmd.push_back('\0');
    const BOOL ok = ::CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
                                     CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    ::CloseHandle(child_stdin_r);
    ::CloseHandle(child_stdout_w);
    if (!ok) {
      ::CloseHandle(child_stdin_w);
      ::CloseHandle(child_stdout_r);
      last_error_ = "CreateProcessA failed";
      return false;
    }
    ::CloseHandle(pi.hThread);
    proc_handle_ = pi.hProcess;
    write_handle_ = child_stdin_w;
    read_handle_ = child_stdout_r;
    running_ = true;
    return true;
#else
    int to_child[2]{-1, -1};
    int from_child[2]{-1, -1};
    if (::pipe(to_child) != 0) {
      last_error_ = "pipe(stdin) failed";
      return false;
    }
    if (::pipe(from_child) != 0) {
      ::close(to_child[0]);
      ::close(to_child[1]);
      last_error_ = "pipe(stdout) failed";
      return false;
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
      ::close(to_child[0]);
      ::close(to_child[1]);
      ::close(from_child[0]);
      ::close(from_child[1]);
      last_error_ = "fork failed";
      return false;
    }
    if (pid == 0) {
      ::dup2(to_child[0], STDIN_FILENO);
      ::dup2(from_child[1], STDOUT_FILENO);
      ::close(to_child[0]);
      ::close(to_child[1]);
      ::close(from_child[0]);
      ::close(from_child[1]);
      std::vector<char *> c_args;
      c_args.reserve(argv.size() + 1);
      for (const auto &a : argv)
        c_args.push_back(const_cast<char *>(a.c_str()));
      c_args.push_back(nullptr);
      ::execvp(c_args[0], c_args.data());
      ::_exit(127);
    }
    ::close(to_child[0]);
    ::close(from_child[1]);
    pid_ = pid;
    write_fd_ = to_child[1];
    read_fd_ = from_child[0];
    running_ = true;
    return true;
#endif
  }

  bool send_json(std::string_view json_body) {
    if (!running_)
      return false;
    const std::string wire =
        (mode_ == framing_mode::content_length)
            ? protocols::encode_jsonrpc_frame(json_body)
            : (std::string(json_body) + "\n");
    return write_raw(wire);
  }

  // Send an already Content-Length framed payload (e.g. build_lsp_initialize).
  bool send_raw(std::string_view wire) {
    if (!running_)
      return false;
    return write_raw(wire);
  }

  [[nodiscard]] std::optional<std::string> read_json(int timeout_ms = 3000) {
    if (!running_)
      return std::nullopt;
    if (!pending_messages_.empty()) {
      std::string front = std::move(pending_messages_.front());
      pending_messages_.erase(pending_messages_.begin());
      return front;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    std::array<char, 2048> buf{};
    while (std::chrono::steady_clock::now() < deadline) {
      const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                           deadline - std::chrono::steady_clock::now())
                           .count();
      const std::ptrdiff_t n = read_some_with_timeout(buf.data(), buf.size(),
                                                      static_cast<int>(std::max<long long>(10, rem)));
      if (n <= 0)
        break;
      const std::string_view chunk(buf.data(), static_cast<std::size_t>(n));
      if (mode_ == framing_mode::content_length) {
        auto frames = decoder_.feed(chunk);
        for (auto &f : frames)
          pending_messages_.push_back(std::move(f));
      } else {
        line_buf_.append(chunk);
        for (;;) {
          const std::size_t nl = line_buf_.find('\n');
          if (nl == std::string::npos)
            break;
          std::string line = line_buf_.substr(0, nl);
          line_buf_.erase(0, nl + 1);
          if (!line.empty() && line.back() == '\r')
            line.pop_back();
          if (!line.empty())
            pending_messages_.push_back(std::move(line));
        }
      }
      if (!pending_messages_.empty()) {
        std::string front = std::move(pending_messages_.front());
        pending_messages_.erase(pending_messages_.begin());
        return front;
      }
    }
    return std::nullopt;
  }

  void close() noexcept {
    running_ = false;
    pending_messages_.clear();
    line_buf_.clear();
#if defined(_WIN32)
    if (write_handle_) {
      ::CloseHandle(write_handle_);
      write_handle_ = nullptr;
    }
    if (read_handle_) {
      ::CloseHandle(read_handle_);
      read_handle_ = nullptr;
    }
    if (proc_handle_) {
      ::WaitForSingleObject(proc_handle_, 200);
      ::TerminateProcess(proc_handle_, 0);
      ::CloseHandle(proc_handle_);
      proc_handle_ = nullptr;
    }
#elif !defined(__EMSCRIPTEN__) && !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    if (write_fd_ >= 0) {
      ::close(write_fd_);
      write_fd_ = -1;
    }
    if (read_fd_ >= 0) {
      ::close(read_fd_);
      read_fd_ = -1;
    }
    if (pid_ > 0) {
      int st = 0;
      if (::waitpid(pid_, &st, WNOHANG) == 0) {
        ::kill(pid_, SIGTERM);
        (void)::waitpid(pid_, &st, 0);
      }
      pid_ = -1;
    }
#endif
  }

  [[nodiscard]] bool is_running() const noexcept { return running_; }
  [[nodiscard]] const std::string &last_error() const noexcept { return last_error_; }

 private:
  framing_mode mode_ = framing_mode::content_length;
  bool running_ = false;
  std::string last_error_;
  protocols::jsonrpc_frame_decoder decoder_{};
  std::string line_buf_;
  std::vector<std::string> pending_messages_;

#if defined(_WIN32)
  HANDLE proc_handle_ = nullptr;
  HANDLE write_handle_ = nullptr;
  HANDLE read_handle_ = nullptr;
#elif !defined(__EMSCRIPTEN__) && !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
  pid_t pid_ = -1;
  int write_fd_ = -1;
  int read_fd_ = -1;
#endif

  bool write_raw(std::string_view data) {
#if defined(_WIN32)
    std::size_t off = 0;
    while (off < data.size()) {
      DWORD written = 0;
      if (!::WriteFile(write_handle_, data.data() + off,
                       static_cast<DWORD>(data.size() - off), &written, nullptr) ||
          written == 0) {
        return false;
      }
      off += written;
    }
    return true;
#elif !defined(__EMSCRIPTEN__) && !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    std::size_t off = 0;
    while (off < data.size()) {
      const ssize_t n = ::write(write_fd_, data.data() + off, data.size() - off);
      if (n <= 0)
        return false;
      off += static_cast<std::size_t>(n);
    }
    return true;
#else
    (void)data;
    return false;
#endif
  }

  std::ptrdiff_t read_some_with_timeout(char *dst, std::size_t cap, int timeout_ms) {
#if defined(_WIN32)
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < end) {
      DWORD avail = 0;
      if (!::PeekNamedPipe(read_handle_, nullptr, 0, nullptr, &avail, nullptr))
        return -1;
      if (avail > 0) {
        DWORD got = 0;
        const DWORD want = static_cast<DWORD>(std::min<std::size_t>(cap, avail));
        if (::ReadFile(read_handle_, dst, want, &got, nullptr) && got > 0)
          return static_cast<std::ptrdiff_t>(got);
        return -1;
      }
      ::Sleep(5);
    }
    return 0;
#elif !defined(__EMSCRIPTEN__) && !(defined(__APPLE__) && defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE)
    pollfd pfd{};
    pfd.fd = read_fd_;
    pfd.events = POLLIN;
    const int pr = ::poll(&pfd, 1, timeout_ms);
    if (pr <= 0)
      return pr;
    return static_cast<std::ptrdiff_t>(::read(read_fd_, dst, cap));
#else
    (void)dst;
    (void)cap;
    (void)timeout_ms;
    return -1;
#endif
  }
};

// Discover available tools from a live MCP stdio server (initialize + tools/list).
[[nodiscard]] inline std::vector<protocols::mcp_tool_info> discover_mcp_tools(
    const std::vector<std::string> &argv, int timeout_ms = 10000) {
  stdio_jsonrpc_client cli(framing_mode::ndjson);
  if (!cli.spawn(argv))
    return {};
  if (!cli.send_json(protocols::build_mcp_initialize(1)))
    return {};
  if (!cli.read_json(timeout_ms))
    return {};
  if (!cli.send_json(protocols::build_mcp_tools_list(2)))
    return {};
  const auto reply = cli.read_json(timeout_ms);
  cli.close();
  if (!reply)
    return {};
  return protocols::parse_mcp_tools_list_response(*reply);
}

// Invoke a single tool on a live MCP stdio server (initialize + tools/call).
[[nodiscard]] inline protocols::mcp_call_result invoke_mcp_tool(
    const std::vector<std::string> &argv, std::string_view tool_name,
    std::string_view arguments_json = "{}", int timeout_ms = 10000) {
  protocols::mcp_call_result out;
  stdio_jsonrpc_client cli(framing_mode::ndjson);
  if (!cli.spawn(argv)) {
    out.is_error = true;
    out.text = "MCP spawn failed: " + cli.last_error();
    return out;
  }
  if (!cli.send_json(protocols::build_mcp_initialize(1)) || !cli.read_json(timeout_ms)) {
    out.is_error = true;
    out.text = "MCP initialize handshake failed";
    return out;
  }
  if (!cli.send_json(protocols::build_mcp_tools_call(2, tool_name, arguments_json))) {
    out.is_error = true;
    out.text = "MCP tools/call write failed";
    return out;
  }
  const auto reply = cli.read_json(timeout_ms);
  cli.close();
  if (!reply) {
    out.is_error = true;
    out.text = "MCP tools/call timed out";
    return out;
  }
  return protocols::parse_mcp_tool_call_result(*reply);
}

// Query live LSP 3.17 textDocument/definition over Content-Length stdio pipes.
[[nodiscard]] inline std::optional<std::string> query_lsp_definition(
    const std::vector<std::string> &argv, std::string_view root_uri, std::string_view file_uri,
    std::int64_t line, std::int64_t character, int timeout_ms = 10000) {
  stdio_jsonrpc_client cli(framing_mode::content_length);
  if (!cli.spawn(argv))
    return std::nullopt;
  if (!cli.send_raw(protocols::build_lsp_initialize(1, root_uri)) || !cli.read_json(timeout_ms)) {
    cli.close();
    return std::nullopt;
  }
  if (!cli.send_raw(protocols::build_lsp_definition(2, file_uri, line, character))) {
    cli.close();
    return std::nullopt;
  }
  const auto reply = cli.read_json(timeout_ms);
  cli.close();
  return reply;
}

}  // namespace pchat::agent::stdio_bridge
