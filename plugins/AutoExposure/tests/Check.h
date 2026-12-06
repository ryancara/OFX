#pragma once

#include <cmath>
#include <cstdlib>
#include <iostream>

#define CHECK(expression) do { \
    if (!(expression)) { \
        std::cerr << __FILE__ << ':' << __LINE__ << ": " << #expression << '\n'; \
        std::exit(1); \
    } \
} while (false)

inline void near(double actual, double expected, double tolerance) {
    if (!(std::abs(actual - expected) <= tolerance)) {
        std::cerr << "Got " << actual << ", expected " << expected << " within " << tolerance << '\n';
        std::exit(1);
    }
}
