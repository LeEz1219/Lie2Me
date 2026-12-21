#pragma once
#include "session.hpp"
namespace sl {
int desktop(const fs::path &root, const fs::path &home, const fs::path &initial, Options opts,
            bool smoke = false);
// Show why the app cannot open. A launcher or a Windows build has no console.
void desktopError(const string &message);
}
