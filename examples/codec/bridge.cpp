#include "codec.hpp"
#include <iostream>

int main() {
    for (unsigned tag = 0; tag < 2; ++tag) {
        for (unsigned payload = 0; payload < 256; ++payload) {
            codec::Message m{tag == 1, static_cast<unsigned char>(payload)}, decoded{};
            auto w = codec::encode(m);
            if (w.bytes[0] != tag || w.bytes[1] != payload ||
                !codec::decode(w.bytes, 2, decoded) ||
                decoded.urgent != m.urgent || decoded.payload != m.payload) {
                std::cerr << "tag=" << tag << " payload=" << payload << '\n';
                return 1;
            }
        }
    }
    std::cout << "checked 512 valid wire vectors\n";
}
