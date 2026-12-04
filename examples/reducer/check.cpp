#include "reducer.hpp"
static unsigned char arbitrary_byte() { unsigned char v; __CPROVER_havoc_object(&v); return v; }
static unsigned arbitrary_unsigned() { unsigned v; __CPROVER_havoc_object(&v); return v; }
int main() {
    reducer::State before;
    for (unsigned i = 0; i < 4; ++i) before.inventory[i] = arbitrary_byte();
    unsigned target = arbitrary_unsigned();
    __CPROVER_assume(target < 4);
    unsigned char members = arbitrary_byte();
    reducer::Complete report = {target, members};
    reducer::State after = reducer::replace(before, report);
    __CPROVER_assert(after.inventory[target] == members, "target exact");
    unsigned other = arbitrary_unsigned();
    __CPROVER_assume(other < 4 && other != target);
    __CPROVER_assert(after.inventory[other] == before.inventory[other], "other preserved");
}
