#include "attention_weights.hpp"
#include <iostream>

int main(int argc, char **argv) try {
    if (argc != 3)
        return 2;
    sl::lips::weights::convert(argv[1], argv[2]);
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
