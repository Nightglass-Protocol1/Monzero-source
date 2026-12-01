# Unit tests for the Wallets page client (gui/src/wallets/OtherWalletsBridge) against a fake app.
#   cmake -S gui/tests/other-wallets -B /tmp/ow-build && cmake --build /tmp/ow-build && /tmp/ow-build/other_wallets_tests
cmake_minimum_required(VERSION 3.10)
project(other_wallets_tests CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
find_package(Qt5 REQUIRED COMPONENTS Core Network Test)
set(SRC ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
add_executable(other_wallets_tests test_other_wallets.cpp ${SRC}/wallets/OtherWalletsBridge.cpp ${SRC}/wallets/OtherWalletsBridge.h)
target_include_directories(other_wallets_tests PRIVATE ${SRC})
target_link_libraries(other_wallets_tests Qt5::Core Qt5::Network Qt5::Test)
