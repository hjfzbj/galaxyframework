// sgs_core/src/rng.cpp —— XorShift128+（方案书 8.2）
#include "sgs/rng.h"

namespace sgs {

XorShift128Plus::XorShift128Plus(uint64_t seed) { this->seed(seed); }

void XorShift128Plus::seed(uint64_t s) {
    // splitmix64 扩散：避免低位相似的相邻 seed 产生相似前几拍输出
    auto splitmix = [](uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    };
    s0_ = splitmix(s);
    s1_ = splitmix(s + 0x9E3779B97F4A7C15ull);
    if (s0_ == 0 && s1_ == 0) s0_ = 1;   // 全零状态会永久输出 0
}

uint64_t XorShift128Plus::next_u64() {
    uint64_t x = s0_;
    const uint64_t y = s1_;
    s0_ = y;
    x ^= x << 23;
    x ^= x >> 17;
    x ^= y;
    x ^= y >> 26;
    s1_ = x;
    return x + y;
}

int XorShift128Plus::rand_int(int lo, int hi) {
    if (hi <= lo) return lo;
    const uint64_t span = static_cast<uint64_t>(hi - lo) + 1ull;
    return lo + static_cast<int>(next_u64() % span);
}

}  // namespace sgs
