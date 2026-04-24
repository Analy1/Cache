
#include <iostream>
#include <string>
#include <chrono>
#include <vector>
#include <iomanip>
#include <random>
#include <algorithm>
#include <array>
#include "LfuCache.hpp"
#include "LruCache.hpp"
#include "CachePolicy.hpp"

using namespace std;

// 辅助函数：打印结果
void printResults(const std::string &testName, int capacity,
                  const std::vector<int> &get_operations,
                  const std::vector<int> &hits)
{
    std::cout << "=== " << testName << " 结果汇总 ===" << std::endl;
    std::cout << "缓存大小: " << capacity << std::endl;

    // 假设对应的算法名称已在测试函数中定义
    std::vector<std::string> names;
    if (hits.size() == 2)
    {
        names = {"LRU", "LFU"};
    }
    else if (hits.size() == 3)
    {
        names = {"LRU", "LFU",  "LRU-K"};
    }
    else if (hits.size() == 4)
    {
        names = {"LRU", "LFU",  "LRU-K", "LFU-Aging"};
    }

    for (size_t i = 0; i < hits.size(); ++i)
    {
        double hitRate = 100.0 * hits[i] / get_operations[i];
        std::cout << (i < names.size() ? names[i] : "Algorithm " + std::to_string(i + 1))
                  << " - 命中率: " << std::fixed << std::setprecision(2)
                  << hitRate << "% ";
        // 添加具体命中次数和总操作次数
        std::cout << "(" << hits[i] << "/" << get_operations[i] << ")" << std::endl;
    }

    std::cout << std::endl; // 添加空行，使输出更清晰
}

// 热点数据访问测试
void testHotDataAccess()
{
    std::cout << "\n=== 测试场景1：热点数据访问测试 ===" << std::endl;
    const int CAPACITY = 20;       // 缓存容量
    const int OPERATIONS = 500000; // 总操作次数
    const int HOT_KEYS = 20;       // 热点数据数量
    const int COLD_KEYS = 5000;    // 冷数据数量

    KLruCache<int, std::string> lru(CAPACITY);
    KLfuCache<int, std::string> lfu(CAPACITY);

    // 生成随机数种子，类似于rand()，但是更好
    std::random_device rd;
    std::mt19937 gen(rd());

    // 基类指针指向派生类对象
    std::array<CachePolicy<int, std::string> *, 2> caches = {&lru, &lfu};
    std::vector<int> hits(2, 0);           // 记录两种策略分别缓存命中次数
    std::vector<int> get_operations(2, 0); // 两种策略分别get访问缓存总次数
    std::vector<std::string> names = {"LRU", "LFU"};
    for (int i = 0; i < caches.size(); ++i)
    {
        // 为所有的缓存对象进行相同的操作序列测试
        for (int key = 0; key < HOT_KEYS; ++key)
        {
            // 现预热缓存，插入一些数据
            std::string value = "value" + std::to_string(key);
            caches[i]->put(key, value);
        }

        // 交替进行put和get操作，模拟真实场景
        for (int op = 0; op < OPERATIONS; ++op)
        {
            // 大多数缓存系统中读比写操作频繁
            // 所以设置30%概率进行写操作
            bool isPut = (gen() % 100 < 30);
            int key;

            // 70%概率访问热点数据，30%概率访问冷数据
            if (gen() % 100 < 70)
                key = gen() % HOT_KEYS; // 热点数据
            else
                key = HOT_KEYS + (gen() % COLD_KEYS);

            if (isPut)
            {
                // 执行put操作
                std::string value = "value" + std::to_string(key) + "_v" + std::to_string(op % 100);
                caches[i]->put(key, value);
            }
            else
            {
                // 执行get操作并记录命中情况
                std::string result;
                get_operations[i]++;
                if (caches[i]->get(key, result))
                {
                    hits[i]++;
                }
            }
        }
    }
    printResults("热点数据访问测试", CAPACITY, get_operations, hits);
}

int main()
{
    testHotDataAccess();
    return 0;
}