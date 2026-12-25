// wtf_size_t：Blink 容器使用的大小类型。
//
// Blink 的 Vector/HashTable/String 都用 32 位的 wtf_size_t 而不是 size_t：
//   - Vector 头部 = 指针(8) + capacity(4) + size(4) = 16 字节，而非 24 字节；
//   - 网页内容可控的大小被限制在 32 位内，配合 CHECK 可阻止很多整数溢出利用。
#ifndef WTF_WTF_SIZE_T_H_
#define WTF_WTF_SIZE_T_H_

#include <cstdint>
#include <limits>

namespace WTF {

using wtf_size_t = uint32_t;
// 查找失败时的返回值。
constexpr wtf_size_t kNotFound = std::numeric_limits<wtf_size_t>::max();

}  // namespace WTF

using WTF::kNotFound;
using WTF::wtf_size_t;

#endif  // WTF_WTF_SIZE_T_H_
