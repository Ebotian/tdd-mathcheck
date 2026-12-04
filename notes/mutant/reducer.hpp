#pragma once

namespace reducer {
struct State { unsigned char inventory[4]; };
struct Complete { unsigned module; unsigned char members; };
struct Partial { unsigned module; unsigned char observed; };

// Bits identify the eight cases. An empty complete report deletes all eight.
constexpr State replace(State before, Complete report) {
    if (report.module < 4)
        before.inventory[report.module] |= report.members;
    return before;
}
}
