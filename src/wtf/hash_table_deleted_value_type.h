// HashTableDeletedValueType：给"可放进哈希表的类"使用的标签类型。
//
// 开放寻址哈希表删除元素时不能把桶直接置空（会切断探测链），而是写入一个
// "已删除"（墓碑，tombstone）标记值。对于指针、整数，可以挑一个不可能出现的值；
// 对于类类型，约定提供：
//   explicit Foo(WTF::HashTableDeletedValueType);   // 构造墓碑
//   bool IsHashTableDeletedValue() const;           // 判断是否墓碑
// 墓碑对象永远不会被析构，也不会被当作正常值使用。
#ifndef WTF_HASH_TABLE_DELETED_VALUE_TYPE_H_
#define WTF_HASH_TABLE_DELETED_VALUE_TYPE_H_

namespace WTF {

enum HashTableDeletedValueType { kHashTableDeletedValue };

}  // namespace WTF

#endif  // WTF_HASH_TABLE_DELETED_VALUE_TYPE_H_
