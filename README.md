# Cache System

一个支持 LRU、LRU-K、LFU 的多策略缓存库，支持哈希分片提高并发性能。

## 特性

- **三种淘汰策略**：LRU / LRU-K / LFU
- **线程安全**：所有操作互斥锁保护
- **高并发优化**：哈希分片减少锁竞争
- **C++17** 标准

## 快速开始

```cpp
#include "LruCache.hpp"

// LRU 缓存
KLruCache<int, string> lru(100);
lru.put(1, "value");
string val;
lru.get(1, val);

// 哈希分片 LRU（高并发）
KHashLruCaches<int, string> hashLru(10000, 8);
hashLru.put(1, "value");
```



## 算法选择

| 场景         | 推荐     |
| :----------- | :------- |
| 通用场景     | LRU      |
| 防缓存污染   | LRU-K    |
| 热点数据明显 | LFU      |
| 高并发       | Hash分片 |

## 编译

bash

```
g++ -std=c++17 -O3 -pthread test.cpp -o cache_test
./cache_test
```
