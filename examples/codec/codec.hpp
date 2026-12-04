#pragma once
namespace codec {
struct Message { bool urgent; unsigned char payload; };
struct Wire { unsigned char bytes[2]; };
constexpr Wire encode(Message m) {
    Wire wire = {{static_cast<unsigned char>(m.urgent), m.payload}};
    return wire;
}
constexpr bool decode(const unsigned char* bytes, unsigned length, Message& out) {
    if (length != 2 || bytes[0] > 1) return false;
    out.urgent = bytes[0] == 1;
    out.payload = bytes[1];
    return true;
}
}
