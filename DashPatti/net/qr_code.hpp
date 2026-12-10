// net/qr_code.hpp — #12: tiny dependency-free QR encoder for join links.
//
// Byte mode, error-correction level L, versions 1-4 (up to 78 bytes) are all
// that a LAN URL needs. Everything is header-only so the px renderer can draw
// the matrix without linking a QR library; no downloads at build time.
#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace dash {

struct QrCode {
    int size = 0;                       // 21, 25, 29 or 33
    std::vector<unsigned char> m;       // row-major, 1 = dark module
    bool dark(int x, int y) const {
        return x >= 0 && y >= 0 && x < size && y < size && m[static_cast<std::size_t>(y) * size + x] != 0;
    }
};

namespace qr_detail {

inline unsigned char gfMul(unsigned char a, unsigned char b) {
    unsigned char z = 0;  // must stay 8-bit between steps, or x^8 leaks in
    for (int i = 7; i >= 0; --i) {
        z = static_cast<unsigned char>((z << 1) ^ ((z >> 7) * 0x11D));
        z = static_cast<unsigned char>(z ^ (((b >> i) & 1) * a));
    }
    return z;
}

// Generator polynomial for `degree` Reed-Solomon check codewords.
inline std::vector<unsigned char> rsGenerator(int degree) {
    std::vector<unsigned char> g(static_cast<std::size_t>(degree), 0);
    g.back() = 1;
    unsigned char root = 1;
    for (int i = 0; i < degree; ++i) {
        for (std::size_t j = 0; j < g.size(); ++j) {
            g[j] = gfMul(g[j], root);
            if (j + 1 < g.size()) g[j] ^= g[j + 1];
        }
        root = gfMul(root, 2);
    }
    return g;
}

inline std::vector<unsigned char> rsRemainder(const std::vector<unsigned char>& data,
                                              const std::vector<unsigned char>& gen) {
    std::vector<unsigned char> rem(gen.size(), 0);
    for (unsigned char b : data) {
        const unsigned char factor = b ^ rem.front();
        rem.erase(rem.begin());
        rem.push_back(0);
        for (std::size_t i = 0; i < rem.size(); ++i)
            rem[i] ^= gfMul(gen[i], factor);
    }
    return rem;
}

struct VersionSpec { int version, dataCw, ecCw, align; };

// Level L, single block for versions 1..4.
inline const VersionSpec* specFor(std::size_t payloadBytes) {
    static const VersionSpec specs[] = {
        {1, 19, 7, 0}, {2, 34, 10, 18}, {3, 55, 15, 22}, {4, 80, 20, 26}};
    for (const VersionSpec& s : specs) {
        // mode(4) + count(8) + payload + terminator must fit the data bits.
        if (4 + 8 + 8 * payloadBytes + 4 <= static_cast<std::size_t>(s.dataCw) * 8) return &s;
    }
    return nullptr;
}

struct BitBuf {
    std::vector<int> bits;
    void put(int value, int n) {
        for (int i = n - 1; i >= 0; --i) bits.push_back((value >> i) & 1);
    }
};

// 5 data bits (ECC level L = 01, mask 0 = 000) + 10 BCH check bits, XOR mask.
inline int formatBits() {
    const int data = (1 << 3) | 0;  // ECC level L = 01, mask 0 = 000
    int rem = data;
    for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    return ((data << 10) | rem) ^ 0x5412;
}

inline bool encode(const std::string& text, QrCode& out) {
    const VersionSpec* spec = specFor(text.size());
    if (!spec) return false;
    const int size = 17 + 4 * spec->version;
    std::vector<unsigned char> data(static_cast<std::size_t>(spec->dataCw), 0);

    BitBuf bb;
    bb.put(0b0100, 4);                       // byte mode
    bb.put(static_cast<int>(text.size()), 8);
    for (unsigned char c : text) bb.put(c, 8);
    bb.put(0, std::min(4, spec->dataCw * 8 - static_cast<int>(bb.bits.size())));
    while (bb.bits.size() % 8 != 0) bb.put(0, 1);
    const std::size_t firstPad = (bb.bits.size() + 7) / 8;
    for (std::size_t i = 0; i < data.size(); ++i) {
        for (int b = 0; b < 8; ++b) {
            if (i * 8 + b < bb.bits.size() && bb.bits[i * 8 + b])
                data[i] |= static_cast<unsigned char>(1 << (7 - b));
        }
    }
    const unsigned char pad[2] = {0xEC, 0x11};
    for (std::size_t i = firstPad; i < data.size(); ++i)
        data[i] = pad[(i - firstPad) % 2];

    std::vector<unsigned char> cw = data;
    const std::vector<unsigned char> ec = rsRemainder(data, rsGenerator(spec->ecCw));
    cw.insert(cw.end(), ec.begin(), ec.end());

    out = QrCode{size, std::vector<unsigned char>(static_cast<std::size_t>(size) * size, 0)};
    auto set = [&](int x, int y, bool dark) {
        if (x >= 0 && y >= 0 && x < size && y < size)
            out.m[static_cast<std::size_t>(y) * size + x] = dark ? 1 : 0;
    };
    std::vector<std::vector<unsigned char>> reserved(
        static_cast<std::size_t>(size), std::vector<unsigned char>(static_cast<std::size_t>(size), 0));
    auto mark = [&](int x, int y) {
        if (x >= 0 && y >= 0 && x < size && y < size) reserved[y][x] = 1;
    };

    // Finder patterns, their separators, and timing columns/rows.
    const int corners[3][2] = {{3, 3}, {size - 4, 3}, {3, size - 4}};
    for (const auto& c : corners) {
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx) {
                mark(c[0] + dx, c[1] + dy);
                const int d = std::max(std::abs(dx), std::abs(dy));
                if (d <= 3) set(c[0] + dx, c[1] + dy, d != 2);
            }
    }
    for (int i = 8; i <= size - 9; ++i) {
        mark(i, 6); mark(6, i);
        set(i, 6, i % 2 == 0);
        set(6, i, i % 2 == 0);
    }
    if (spec->align > 0) {
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                mark(spec->align + dx, spec->align + dy);
                const int d = std::max(std::abs(dx), std::abs(dy));
                set(spec->align + dx, spec->align + dy, d != 1);
            }
    }

    // Format information (two copies) and the fixed dark module.
    const int f = formatBits();
    auto bit = [&](int i) { return (f >> i) & 1; };
    for (int i = 0; i <= 5; ++i) { mark(8, i); set(8, i, bit(i)); }
    mark(8, 7); set(8, 7, bit(6));
    mark(8, 8); set(8, 8, bit(7));
    mark(7, 8); set(7, 8, bit(8));
    for (int i = 9; i <= 14; ++i) { mark(14 - i, 8); set(14 - i, 8, bit(i)); }
    for (int i = 0; i <= 7; ++i) { mark(size - 1 - i, 8); set(size - 1 - i, 8, bit(i)); }
    for (int i = 8; i <= 14; ++i) { mark(8, size - 15 + i); set(8, size - 15 + i, bit(i)); }
    mark(8, size - 8); set(8, size - 8, true);

    // Zig-zag data placement, skipping function modules; mask 0.
    int byteIndex = 0, bitIndex = 7, row = size - 1, inc = -1;
    for (int col = size - 1; col > 0; col -= 2) {
        if (col == 6) col = 5;
        for (;;) {
            for (int c = 0; c < 2; ++c) {
                const int x = col - c;
                if (reserved[row][x]) continue;
                bool v = false;
                if (byteIndex < static_cast<int>(cw.size()))
                    v = ((cw[byteIndex] >> bitIndex) & 1) != 0;
                if (--bitIndex < 0) { bitIndex = 7; ++byteIndex; }
                const bool masked = v ^ (((x + row) % 2) == 0);
                set(x, row, masked);
            }
            row += inc;
            if (row < 0 || row >= size) { row -= inc; inc = -inc; break; }
        }
    }
    return true;
}

}  // namespace qr_detail

inline bool encodeQr(const std::string& text, QrCode& out) {
    return qr_detail::encode(text, out);
}

}  // namespace dash
