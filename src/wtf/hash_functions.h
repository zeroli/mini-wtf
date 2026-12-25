// 哈希函数：把各种基本类型映射为 32 位哈希值。
//
// WTF 的哈希表是开放寻址 + 2 的幂容量，下标 = hash & (size - 1)，只用到低位。
// 所以哈希函数必须把输入的每一位都充分"搅拌"到低位上：
//   - 指针的低 3~4 位总是 0（对齐），高位几乎相同 → 直接用会严重冲突；
//   - 连续整数 0,1,2,... 直接用虽然不冲突，但 0,16,32,... 这类步长会全部撞到同一个桶。
// 这里使用 Thomas Wang 的整数混合函数（Blink 沿用至今），它是可逆的（双射），
// 因此不同的 32 位整数绝不会产生相同哈希。
#ifndef WTF_HASH_FUNCTIONS_H_
#define WTF_HASH_FUNCTIONS_H_

#include <cstdint>
#include <cstring>
#include <type_traits>

namespace WTF {

// Thomas Wang 32 位整数哈希（可逆）。
inline uint32_t HashInt(uint32_t key) {
  key += ~(key << 15);
  key ^= (key >> 10);
  key += (key << 3);
  key ^= (key >> 6);
  key += ~(key << 11);
  key ^= (key >> 16);
  return key;
}
inline uint32_t HashInt(uint16_t key) { return HashInt(static_cast<uint32_t>(key)); }
inline uint32_t HashInt(uint8_t key) { return HashInt(static_cast<uint32_t>(key)); }

// Thomas Wang 64 位 → 32 位哈希。
inline uint32_t HashInt(uint64_t key) {
  key += ~(key << 32);
  key ^= (key >> 22);
  key += ~(key << 13);
  key ^= (key >> 8);
  key += (key << 3);
  key ^= (key >> 15);
  key += ~(key << 27);
  key ^= (key >> 31);
  return static_cast<uint32_t>(key);
}

// 任意整数类型：按宽度转成对应的无符号类型再哈希。
template <typename T>
inline uint32_t HashIntegral(T key) {
  static_assert(std::is_integral_v<T> && sizeof(T) <= 8, "");
  if constexpr (sizeof(T) <= 4)
    return HashInt(static_cast<uint32_t>(static_cast<std::make_unsigned_t<T>>(key)));
  else
    return HashInt(static_cast<uint64_t>(key));
}

// 把两个 32 位哈希合成一个（用于 std::pair 等组合键）。
// 思路：分别乘以两个 64 位奇数随机常数后相加，取 64 位结果的高 32 位——
// 乘法的高位受输入所有位的影响最大。常数必须是 64 位的：若只用 32 位常数，
// 小输入（如 1、2）的乘积根本到不了高 32 位，结果会全是 0（单元测试覆盖了这个坑）。
inline uint32_t HashInts(uint32_t key1, uint32_t key2) {
  constexpr uint64_t kRandom1 = 0x9E3779B97F4A7C15ull;
  constexpr uint64_t kRandom2 = 0xC2B2AE3D27D4EB4Full;
  uint64_t product = kRandom1 * key1 + kRandom2 * key2;
  return static_cast<uint32_t>(product >> 32);
}

inline uint32_t HashPointer(const void* p) {
  return HashInt(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)));
}

// 浮点数按位哈希：+0.0 与 -0.0 视为不同键，NaN 可以作为键（与 HashTraits::Equal 一致）。
inline uint32_t HashFloat(float f) {
  uint32_t bits;
  std::memcpy(&bits, &f, sizeof bits);
  return HashInt(bits);
}
inline uint32_t HashFloat(double d) {
  uint64_t bits;
  std::memcpy(&bits, &d, sizeof bits);
  return HashInt(bits);
}

// 双重哈希（double hashing）的第二个哈希：冲突时探测步长 = DoubleHash(h) | 1。
// 步长为奇数、容量为 2 的幂 → 两者互质 → 探测序列能遍历整张表。
// 与线性探测相比，不同起点的探测序列很快分开，不会形成"主聚集"。
inline uint32_t DoubleHash(uint32_t key) {
  key = ~key + (key >> 23);
  key ^= (key << 12);
  key ^= (key >> 7);
  key ^= (key << 2);
  key ^= (key >> 20);
  return key;
}

}  // namespace WTF

#endif  // WTF_HASH_FUNCTIONS_H_
