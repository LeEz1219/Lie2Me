#pragma once

#include "util.hpp"

namespace sl::camera {
// Enumerating /dev alone also yields UVC metadata, codecs and output nodes.
struct Node {
    unsigned number;
    string label;
    string capabilities;
    bool accessible;
};
struct Mode {
    uint32_t fourcc, width, height, numerator, denominator;
};
Json choices(vector<Node> nodes);
vector<string> preferred(const vector<Mode> &modes);
} // namespace sl::camera
