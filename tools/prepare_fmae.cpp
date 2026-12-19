#include "fmae_weights.hpp"
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    try {
        sl::fmae::convert(argv[1], argv[2]);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
