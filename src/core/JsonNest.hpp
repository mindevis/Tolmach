#pragma once

#include <string>

namespace tolmach {

struct JsonNest {
    int& depth;
    bool ok;

    JsonNest(int& depth, std::string& error, int limit = 32) : depth(depth), ok(depth < limit) {
        if (ok) {
            ++depth;
        } else {
            error = "JSON слишком глубоко вложен";
        }
    }

    ~JsonNest() {
        if (ok) {
            --depth;
        }
    }

    JsonNest(const JsonNest&) = delete;
    JsonNest& operator=(const JsonNest&) = delete;
};

}  // namespace tolmach
