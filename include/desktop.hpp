#pragma once
#include "session.hpp"
namespace sl {
int desktop(const fs::path &root, const fs::path &home, const fs::path &initial, Options opts,
            bool smoke = false);
}
