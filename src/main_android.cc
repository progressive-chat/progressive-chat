// SPDX-License-Identifier: AGPL-3.0-only
// Zero-Java Android NativeActivity entrypoint bridged by j4niwzis/SDL fork.
#include <SDL3/SDL.h>
#include <SDL3/SDL_nativeactivity.h>
#include <android/log.h>
#include <android/native_activity.h>

#include <fcntl.h>
#include <unistd.h>

#include <csignal>
#include <cstddef>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>

int pchat_main();

namespace {

constexpr const char *kLogTag = "progressive-chat";

extern "C" void on_fatal_signal(int signo, siginfo_t *info, void *) {
  __android_log_print(ANDROID_LOG_ERROR, kLogTag, "fatal signal %d code %d addr %p", signo,
                      info ? info->si_code : 0, info ? info->si_addr : nullptr);
  std::signal(signo, SIG_DFL);
  std::raise(signo);
}

struct signal_guard {
  signal_guard() {
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
      struct sigaction act{};
      act.sa_sigaction = &on_fatal_signal;
      sigemptyset(&act.sa_mask);
      act.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESTART;
      sigaction(sig, &act, nullptr);
    }
  }
} kSignalGuard;

void redirect_stderr_to_logcat() {
  static bool started = false;
  if (std::exchange(started, true))
    return;
  int fds[2];
  if (pipe(fds) != 0)
    return;
  (void)fcntl(fds[1], F_SETPIPE_SZ, 1 << 20);
  if (dup2(fds[1], STDERR_FILENO) < 0) {
    close(fds[0]);
    close(fds[1]);
    return;
  }
  close(fds[1]);
  std::setvbuf(stderr, nullptr, _IONBF, 0);
  std::thread([fd = fds[0]] {
    std::string pending;
    char buf[1024];
    for (;;) {
      const ssize_t n = read(fd, buf, sizeof(buf));
      if (n <= 0)
        return;
      pending.append(buf, static_cast<std::size_t>(n));
      for (std::size_t nl; (nl = pending.find('\n')) != std::string::npos;
           pending.erase(0, nl + 1)) {
        pending[nl] = '\0';
        __android_log_write(ANDROID_LOG_INFO, kLogTag, pending.c_str());
      }
      if (pending.size() > 3000) {
        __android_log_write(ANDROID_LOG_INFO, kLogTag, pending.c_str());
        pending.clear();
      }
    }
  }).detach();
}

int android_run(int, char **) {
  redirect_stderr_to_logcat();
  __android_log_print(ANDROID_LOG_INFO, kLogTag, "starting progressive-chat");
  return pchat_main();
}

}  // namespace

extern "C" __attribute__((visibility("default"))) void ANativeActivity_onCreate(
    ANativeActivity *activity, void *saved, size_t size) {
  SDL_AndroidNativeActivity(activity, saved, size, android_run);
}
