#include "codec.hpp"
static unsigned char arbitrary_byte() { unsigned char v; __CPROVER_havoc_object(&v); return v; }
static bool arbitrary_bool() { return (arbitrary_byte() & 1) != 0; }
int main() {
    codec::Message input = {arbitrary_bool(), arbitrary_byte()}; codec::Message output = {false, 0};
    codec::Wire wire = codec::encode(input);
    bool valid = codec::decode(wire.bytes, 2, output);
    __CPROVER_assert(valid && output.urgent == input.urgent && output.payload == input.payload,
                     "production roundtrip");
    unsigned char bytes[2] = {arbitrary_byte(), arbitrary_byte()};
    valid = codec::decode(bytes, 2, output);
    __CPROVER_assert(valid == (bytes[0] <= 1), "recognize tags");
    unsigned char short_buffer[1] = {arbitrary_byte()};
    valid = codec::decode(short_buffer, 1, output);
    __CPROVER_assert(!valid, "reject truncated");
}
