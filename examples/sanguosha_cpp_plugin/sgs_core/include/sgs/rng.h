// sgs_core/include/sgs/rng.h —— 随机性唯一入口（方案书 8.2）
//
// ★确定性红线：引擎内所有随机必须经本接口。禁止 rand() / std::random_device，
//   且 sgs_core **不得读时钟**（不 include <chrono>，见 8.2 依赖红线）——
//   seed 由调用方注入，保证同 seed + 同操作序列可完整复现（L4 回放）。
#pragma once
#include <cstdint>
#include <vector>

namespace sgs {

class SgsRng {
public:
    virtual ~SgsRng() = default;
    virtual int      rand_int(int lo, int hi) = 0;            // [lo, hi] 闭区间
    virtual uint64_t next_u64() = 0;

    // ★洗牌必须是泛型模板（虚函数不能是模板，故走"模板方法 + 纯虚底层"）：
    //   除牌堆 vector<CardId> 外，身份分配（洗 RoleId 数组）与选将候选池
    //   （从武将池随机抽 N 名）都要洗非 CardId 容器。
    template <class T> void shuffle(std::vector<T>& v) {
        for (std::size_t i = v.size(); i > 1; --i) {          // Fisher-Yates（倒序）
            std::size_t j = static_cast<std::size_t>(
                rand_int(0, static_cast<int>(i - 1)));
            if (j != i - 1) std::swap(v[i - 1], v[j]);
        }
    }
    // 从 v 中无放回随机取 n 个（选将候选池抽卡；n > v.size() 时返回全部）
    template <class T> std::vector<T> sample(std::vector<T> v, std::size_t n) {
        shuffle(v);
        if (n < v.size()) v.resize(n);
        return v;
    }
};

// 生产实现：XorShift128+（快、可播种、跨平台一致）。
class XorShift128Plus : public SgsRng {
public:
    explicit XorShift128Plus(uint64_t seed = 0x9E3779B97F4A7C15ull);
    void     seed(uint64_t s);
    int      rand_int(int lo, int hi) override;
    uint64_t next_u64() override;
private:
    uint64_t s0_, s1_;
};

}  // namespace sgs
