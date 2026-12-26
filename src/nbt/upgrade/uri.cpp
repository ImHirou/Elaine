// SPDX-License-Identifier: GPL-3.0-or-later
// java.net.URI$Parser.parse, as far as it says whether an address is one. Method by method, by its names; the sets of characters
// are its masks (bit c of the first word for a character below 64, of the second for one below 128; bit 0: escapes and what is
// not ASCII).
#include "nbt/upgrade/uri.hpp"

#include "base/types.hpp"

namespace nbt::upgrade {

namespace {

using sv = std::string_view;

struct Set {
    u64 low, high;
};
constexpr u64 kEscapes = 1;  // L_ESCAPED
constexpr Set kDigit{287948901175001088, 0}, kHex{287948901175001088, 541165879422},
    kUric{static_cast<u64>(-5764607720602730495), 5188146765093666815}, kPath{3458764316252045313, 5188146764422578175},
    kRegName{3458623578763689985, 5188146764422578175}, kUserInfo{3458623578763689985, 5188146764422578174},
    kServer{3458623578763689985, 5188146765093666815}, kServerPercent{3458623716202643457, 5188146765093666815},
    kScopeId{288019269919178752, 576460745995190270};

class Parser {
  public:
    explicit Parser(sv s) : s_(s) {}

    bool parse() {
        const usize n = s_.size(), colon = s_.find_first_of("/?#:");
        if (colon == sv::npos || s_[colon] != ':') return false;  // (none has no scheme, and is refused by who asks)
        if (!is_http(s_.substr(0, colon))) return false;
        usize p = colon + 1;
        if (at(p, '/')) {
            if (!hierarchical(p)) return false;
        } else {
            const usize q = to_any(p, "#");
            if (q == p || !all(p, q, kUric)) return false;  // "scheme-specific part"
            p = q;
        }
        return p == n || all(p + 1, n, kUric);  // (what is left begins with "#")
    }

  private:
    static bool is_http(sv scheme) {
        if (scheme.size() != 4 && scheme.size() != 5) return false;
        for (usize i = 0; i < scheme.size(); ++i)
            if ((scheme[i] | 0x20) != "https"[i]) return false;
        return true;
    }
    static bool in(char c, Set set) {
        const u8 u = static_cast<u8>(c);
        return u != 0 && u < 128 && ((u < 64 ? set.low : set.high) >> (u & 63) & 1);
    }
    bool at(usize p, char c) const { return p < s_.size() && s_[p] == c; }
    usize to_any(usize p, sv stop) const {
        const usize q = s_.find_first_of(stop, p);
        return q == sv::npos ? s_.size() : q;
    }

    // scanEscape: how long what stands there is, if a set with escapes takes it; 0: it does not.
    usize escape(usize p, usize n) const {
        const u8 c = static_cast<u8>(s_[p]);
        if (c == '%') return p + 3 <= n && in(s_[p + 1], kHex) && in(s_[p + 2], kHex) ? 3 : 0;
        if (c < 0xC2) return 0;  // (0xC0: nought)
        const usize bytes = c < 0xE0 ? 2 : 3;
        if (p + bytes > n) return 0;
        u32 unit = c & (bytes == 2 ? 0x1F : 0x0F);
        for (usize i = 1; i < bytes; ++i) unit = unit << 6 | (static_cast<u8>(s_[p + i]) & 0x3F);
        // Character.isISOControl, isSpaceChar
        if (unit <= 0xA0 || unit == 0x1680 || (unit >= 0x2000 && unit <= 0x200A) || unit == 0x2028 || unit == 0x2029 ||
            unit == 0x202F || unit == 0x205F || unit == 0x3000)
            return 0;
        return bytes;
    }
    usize scan(usize p, usize n, Set set) const {
        while (p < n) {
            if (in(s_[p], set)) {
                ++p;
                continue;
            }
            const usize bytes = set.low & kEscapes ? escape(p, n) : 0;
            if (bytes == 0) break;
            p += bytes;
        }
        return p;
    }
    bool all(usize p, usize n, Set set) const { return scan(p, n, set) >= n; }  // checkChars

    bool hierarchical(usize& p) {
        const usize n = s_.size();
        if (at(p, '/') && at(p + 1, '/')) {
            p += 2;
            const usize q = to_any(p, "/?#");
            if (q > p) {
                if (!authority(p, q)) return false;
            } else if (q >= n) {
                return false;  // "authority"
            }
            p = q;
        }
        usize q = to_any(p, "?#");
        if (!all(p, q, kPath)) return false;
        p = q;
        if (at(p, '?')) {
            q = to_any(++p, "#");
            if (!all(p, q, kUric)) return false;
            p = q;
        }
        return true;
    }

    // What is all of a registry's name is one whatever a server's would be ("new URI(s)" does not ask for a server's), which
    // leaves the servers that are no such: an address in brackets.
    bool authority(usize p, usize n) {
        if (all(p, n, kRegName)) return true;
        const usize bracket = to_any(p, "]");
        return all(p, n, bracket > p ? kServerPercent : kServer) && server(p, n);
    }
    bool server(usize p, usize n) {
        if (const usize q = s_.find('@', p); q < n) {
            if (!all(p, q, kUserInfo)) return false;
            p = q + 1;
        }
        // (parseIPv4Address and parseHostname take no bracket, and without one it was a registry's name - or has a "%" that is
        // none.)
        if (p >= n || s_[p] != '[') return false;
        const usize q = s_.find(']', ++p);
        if (q >= n || q == p) return false;  // "closing bracket for IPv6 address"
        const usize percent = s_.find('%', p);
        if (percent < q && percent > p) {
            if (!ipv6(p, percent) || percent + 1 == q || !all(percent + 1, q, kScopeId)) return false;
        } else if (!ipv6(p, q)) {
            return false;
        }
        p = q + 1;
        if (p == n) return true;
        if (s_[p] != ':') return false;
        if (!all(++p, n, kDigit)) return false;
        u64 port = 0;  // Integer.parseInt
        for (; p < n; ++p)
            if ((port = port * 10 + static_cast<u64>(s_[p] - '0')) > INT32_MAX) return false;
        return true;
    }

    // scanByte: behind a number of up to 255, however many noughts stand before it; where it began if there is none.
    usize byte(usize p, usize n) const {
        const usize q = scan(p, n, kDigit);
        usize i = p;
        while (i < q && s_[i] == '0') ++i;
        if (q - i > 3) return p;
        u32 v = 0;
        for (; i < q; ++i) v = v * 10 + static_cast<u32>(s_[i] - '0');
        return v <= 255 ? q : p;
    }
    bool ipv4(usize p, usize n) const {  // takeIPv4Address: all of it
        for (int i = 0; i < 4; ++i) {
            if (i && !(p < n && s_[p++] == '.')) return false;
            const usize q = byte(p, n);
            if (q == p) return false;
            p = q;
        }
        return p == n;
    }

    enum class Seq : u8 { kNone, kSome, kBad };
    // scanHexSeq: `p` goes behind it.
    Seq hex_seq(usize& p, usize n) {
        usize q = scan(p, n, kHex);
        if (q == p || (q < n && s_[q] == '.')) return Seq::kNone;
        if (q > p + 4) return Seq::kBad;
        bytes_ += 2;
        p = q;
        while (p < n && s_[p] == ':' && !(p + 1 < n && s_[p + 1] == ':')) {
            q = scan(p + 1, n, kHex);
            if (q == p + 1) return Seq::kBad;
            if (q < n && s_[q] == '.') break;
            if (q > p + 5) return Seq::kBad;
            bytes_ += 2;
            p = q;
        }
        return Seq::kSome;
    }
    bool hex_post(usize& p, usize n) {  // scanHexPost
        if (p == n) return true;
        const Seq seq = hex_seq(p, n);
        if (seq == Seq::kBad) return false;
        if (seq == Seq::kSome) {
            if (p >= n || s_[p] != ':') return true;
            ++p;
        }
        if (!ipv4(p, n)) return false;
        bytes_ += 4;
        p = n;
        return true;
    }
    bool ipv6(usize p, usize n) {  // parseIPv6Reference
        const auto pair = [&] { return p + 1 < n && s_[p] == ':' && s_[p + 1] == ':'; };
        bool zeros = false;
        bytes_ = 0;
        const Seq seq = hex_seq(p, n);
        if (seq == Seq::kBad) return false;
        if (pair()) {
            zeros = true;
            p += 2;
            if (!hex_post(p, n)) return false;
        } else if (seq == Seq::kSome && p < n && s_[p] == ':') {
            if (!ipv4(p + 1, n)) return false;
            bytes_ += 4;
            p = n;
        }
        return p == n && (zeros ? bytes_ < 16 : bytes_ == 16);
    }

    sv s_;
    u32 bytes_ = 0;  // ipv6byteCount
};

}  // namespace

bool valid_uri(sv s) { return Parser(s).parse(); }

}  // namespace nbt::upgrade
