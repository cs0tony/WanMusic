// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <iostream>
#include <string_view>
#include <thread>

// Exercise real child processes without relying on shell commands in PATH.
int main(int argc, char **argv)
{
    if (argc != 2)
        return 1;
    const std::string_view mode(argv[1]);
    if (mode == "echo") {
        std::cout << std::cin.rdbuf();
        return 0;
    }
    if (mode == "fail") {
        std::cout << "out\n";
        std::cerr << "bad\n";
        return 3;
    }
    if (mode == "wait") {
        std::this_thread::sleep_for(std::chrono::seconds(30));
        return 0;
    }
    return 1;
}
