# SPDX-License-Identifier: AGPL-3.0-only
# Headless C++26 module test suites (compile and run without GPU or windowing).

add_custom_target(pchat-tests)

function(pchat_add_test name)
  add_executable(pchat-${name}-test)
  target_sources(pchat-${name}-test PRIVATE
    FILE_SET CXX_MODULES BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
    FILES ${name}_test.cc)
  target_compile_features(pchat-${name}-test PRIVATE cxx_std_26)
  target_compile_options(pchat-${name}-test PRIVATE ${pchat_std_flags})
  target_link_libraries(pchat-${name}-test PRIVATE ${ARGN})
  add_test(NAME pchat-${name}-test COMMAND pchat-${name}-test)
  add_dependencies(pchat-tests pchat-${name}-test)
endfunction()

pchat_add_test(core pchat_core)
pchat_add_test(crypto pchat_crypto)
pchat_add_test(e2ee pchat_crypto pchat_proto pchat_runtime pchat_core pchat_net)
pchat_add_test(net pchat_net)
pchat_add_test(store pchat_store)
pchat_add_test(proto pchat_proto)
pchat_add_test(agent pchat_agent)
pchat_add_test(live_clients pchat_runtime pchat_proto pchat_agent pchat_net pchat_store)
pchat_add_test(m5_m6 pchat_core pchat_crypto pchat_proto pchat_agent pchat_runtime pchat_net)
pchat_add_test(m8_m9 pchat_core pchat_crypto pchat_proto pchat_wm pchat_applets pchat_runtime pchat_net)
pchat_add_test(m10_m11 pchat_core pchat_crypto pchat_proto pchat_runtime pchat_net)
if(WIN32)
  target_link_libraries(pchat-m10_m11-test PRIVATE ws2_32)
endif()
pchat_add_test(m12_m13 pchat_core pchat_crypto pchat_store pchat_proto pchat_wm pchat_applets pchat_runtime pchat_net)
pchat_add_test(m14_m15 pchat_core pchat_agent pchat_runtime)
pchat_add_test(m16_m17 pchat_core pchat_crypto pchat_net pchat_agent pchat_applets pchat_runtime)
if(WIN32)
  target_link_libraries(pchat-m16_m17-test PRIVATE ws2_32)
endif()
pchat_add_test(wm pchat_wm)
pchat_add_test(theme pchat_theme)
