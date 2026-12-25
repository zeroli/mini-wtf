# Step 09：HashMap、HashCountedSet 与 HashTranslator

> tag: `step-09-hash-map`

## 本步新增

| 文件 | 作用 | 对应 Chromium |
| --- | --- | --- |
| `wtf/key_value_pair.h` | `KeyValuePair`、`KeyValuePairHashTraits`、`KeyValuePairExtractor` | `wtf/key_value_pair.h`、`wtf/hash_traits.h` |
| `wtf/hash_map.h` | `HashMap<K, V, KeyTraits, MappedTraits>` | `wtf/hash_map.h` |
| `wtf/hash_counted_set.h` | `HashCountedSet<T>`（多重集合） | `wtf/hash_counted_set.h` |
| `wtf/hash_set.h`（修改） | 新增 `Find/Contains/AddWithTranslator<Translator>` | 同名 API |
| `wtf/hash_traits.h`（修改） | 主模板改为继承 `GenericHashTraits<T>` | `GenericHashTraits` |

## 1. HashMap 只是 HashTable 的一层薄皮

```
HashMap<K, V>
  └─ HashTable<K, KeyValuePair<K,V>, KeyValuePairExtractor,
               KeyValuePairHashTraits<KeyTraits, MappedTraits>, KeyTraits>
```

Step 08 的 `HashTable` 已经把"桶里存什么（Value）"与"按什么查（Key）"拆开：
`Extractor` 负责从 Value 中取出 Key。HashSet 用 `IdentityExtractor`（Value 就是 Key），
HashMap 用 `KeyValuePairExtractor`（取 `pair.key`）。所以 HashMap 几乎不含算法代码。

## 2. KeyValuePair 与它的 traits

```cpp
template <typename K, typename V>
struct KeyValuePair { K key; V value; };
```

用自定义结构而不是 `std::pair`，是为了字段名可读（`it->key` / `it->value`），
也方便给它写专属的 `VectorTraits`（两个成员都可 memcpy 移动时，整个 pair 也可以，
这样 Rehash 走 memcpy 快路径）。

`KeyValuePairHashTraits` 的关键规则：**空桶和墓碑只看 key**。

| 操作 | 实现 |
| --- | --- |
| `EmptyValue()` | `{KeyTraits::EmptyValue(), ValueTraits::EmptyValue()}` |
| `IsEmptyValue(p)` | `KeyTraits::IsEmptyValue(p.key)` |
| `ConstructDeletedValue(p)` | key 构造成墓碑，value 设为空值（释放资源，如 `unique_ptr`） |
| `IsDeletedValue(p)` | `KeyTraits::IsDeletedValue(p.key)` |
| `kEmptyValueIsZero` | 两者都为 true 才为 true（才能 memset 建表） |
| `kNeedsDestruction` | 任一为 true 即为 true |

因此 value 类型完全不需要"特殊值"，任何可默认构造的类型都能当 mapped value。

## 3. GenericHashTraits：主模板的默认行为

此前 `HashTraits<T>` 主模板是空的，只有整数、指针等特化可用。现在主模板继承
`GenericHashTraits<T>`，提供：

```cpp
static T EmptyValue() { return T(); }
static bool IsEmptyValue(const T& v) { return v == T(); }
```

这对 **mapped value** 已经足够（`at()` 找不到时返回 `EmptyValue()`，pair 的空值也要它）。
作为 key 时，用户类型仍需显式特化（提供 hash、墓碑），否则编译报错——这是有意的。

## 4. 插入语义：insert / Set / at / Take

| API | 键已存在时 | 返回 |
| --- | --- | --- |
| `insert(k, v)` | **不覆盖** | `AddResult{stored_value, is_new_entry}` |
| `Set(k, v)` | 覆盖 value | `AddResult` |
| `at(k)` | — | value 的**拷贝**；不存在返回 `MappedTraits::EmptyValue()` |
| `Take(k)` | 移出 value 并删除条目 | 移出的值或空值 |
| `find(k)` | — | 迭代器（`it->key`、`it->value`） |

`insert` 不覆盖带来一个常用的"一次哈希完成查找+插入"惯用法：

```cpp
auto result = map.insert(key, 0);
result.stored_value->value++;     // 新键为 1，旧键原地 +1
```

对比 `if (!map.Contains(k)) map.Set(k, ...)` 要哈希、探测两次。
注意 `stored_value` 指向桶内，下一次插入可能 rehash，指针随之失效。

## 5. HashTranslator：异构查找

最重要的扩展点。Translator 是一组静态函数：

```cpp
struct StringViewTranslator {
  static unsigned GetHash(std::string_view s);              // 与 Key 的哈希一致！
  static bool Equal(const Name& stored, std::string_view s); // 用外部类型比较
  static void Translate(Name& location, std::string_view s); // 仅在需要插入时构造
};

map.Find<StringViewTranslator>(std::string_view("abc"));     // 不构造 Name
set.AddWithTranslator<StringViewTranslator>(view);           // 不存在时才构造
```

约束：**同一个元素，Translator::GetHash(外部形式) 必须等于 KeyTraits::GetHash(Key)**，
`Equal` 必须与 Key 的相等语义一致（或者更宽松但整表都用同一 Translator，比如
测试里的 ASCII 大小写不敏感集合）。

用途：
- 用 `const char*` / `string_view` 查 `String` 键的表，省一次堆分配；
- **AtomicString 表（Step 14）**：拿到一串 UTF-8/LChar/UChar 字符，先用 translator 查表，
  命中就直接复用已有 `StringImpl`，未命中才在 `Translate` 中创建——这正是字符串驻留的核心。
- 测试 `HashMap: translator lookup` 用构造计数器验证查找过程中确实一个 `Name` 也没构造。

HashMap 内部用 `HashMapTranslatorAdapter` 把用户 translator 的
`Translate(key&, k)` 适配成 HashTable 需要的 `Translate(pair&, k, mapped)`；
HashSet 用一个私有的 `TranslatorAdapter` 忽略额外参数。

## 6. Keys() / Values()

```cpp
for (const auto& k : map.Keys()) ...
for (auto& v : map.Values()) ...
```

通过一个投影迭代器包装底层迭代器实现，不拷贝任何数据。

## 7. HashCountedSet

```cpp
HashCountedSet<String> words;
words.insert(w);           // 计数 +1
words.count(w);            // 查询
words.erase(w);            // 计数 -1，减到 0 时移除并返回 true
words.RemoveAll(w);        // 直接移除
```

实现就是 `HashMap<T, unsigned>` + 第 4 节的 AddResult 惯用法；重复元素只占一个桶，
测试插入 10000 次（只有 10 个不同值）后 size 为 10、容量仍不超过 32。

## 8. 测试要点（`tests/hash_map_test.cc`）

- `insert` 与 `Set` 的覆盖差异；AddResult 原地更新；
- 与 `std::unordered_map<int, std::string>` 做随机操作对拍；
- `unique_ptr` 值：erase/Take/析构时对象数正确（墓碑会释放 value）；
- `scoped_refptr` 键用裸指针查找（`PeekInType`）；
- Translator 查找不构造 key；大小写不敏感的 HashSet；
- HashCountedSet 计数、移除、容量。

## 与 Chromium 的差异

- Blink 的 HashMap 还支持 `MappedTraits::PeekOutType`、Oilpan GC 的 trace/weak 处理，本项目省略；
- Blink 的 `at()` 对智能指针返回裸指针（PeekOut），这里统一返回拷贝，`unique_ptr` 值请用 `find`/`Take`。
