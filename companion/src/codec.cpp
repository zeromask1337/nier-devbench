#include "control.hpp"
#include <charconv>
#include <iterator>
#include <limits>
#include <string_view>

namespace ndb::control {
extern "C" double ndb_decimal(const uint8_t* data, size_t size) {
    auto begin = reinterpret_cast<const char*>(data);
    double x;
    auto r = std::from_chars(begin, begin + size, x);
    return r.ec == std::errc{} && r.ptr == begin + size ? x : std::numeric_limits<double>::quiet_NaN();
}

extern "C" uint32_t ndb_travel_id(const uint8_t* data, size_t size) {
    const std::string_view key(reinterpret_cast<const char*>(data), size);
    for (size_t i = 0; i < std::size(keys); ++i)
        if (key == keys[i]) return uint32_t(i + 1);
    return 0;
}

// Preserve the protocol's shortest round-tripping decimal representation.
// Float and double have different canonical spellings for the same value.
template<class T>
static size_t encode(T n, uint8_t* data, size_t cap) {
    auto begin = reinterpret_cast<char*>(data);
    auto r = std::to_chars(begin, begin + cap, n);
    return r.ec == std::errc{} ? size_t(r.ptr - begin) : 0;
}

extern "C" size_t ndb_i64(int64_t n, uint8_t* data, size_t cap) { return encode(n, data, cap); }
extern "C" size_t ndb_f32(float n, uint8_t* data, size_t cap) { return encode(n, data, cap); }
extern "C" size_t ndb_f64(double n, uint8_t* data, size_t cap) { return encode(n, data, cap); }
} // namespace ndb::control
