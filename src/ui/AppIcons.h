#pragma once

#include <cstddef>
#include <utility>
#include <vector>

// The app icon as PNG data in several sizes, embedded by CMake from resources/icons.
const std::vector<std::pair<const unsigned char *, size_t>> &tviewIcons();
