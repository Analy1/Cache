#pragma once
#include <iostream>
#include <cstring>
#include <list>
#include <mutex>
#include <unordered_map>
#include <memory>
#include "CachePolicy.hpp"
#include <functional>
#include<climits>
#include<thread>

using namespace std;


/*
LFU:把使用频率最小的数据置换出去。这种算法更多是从使用频率的角度（但是当缓存满时，如果最低访问频次的缓存数据有多个，就需要考虑哪个元素最近最久未被访问）去考虑的。
    缺点：
        频率爆炸问题
        过时热点数据占用缓存
        冷启动
        不适合短期热点
        缺乏动态适应性
        锁的粒度大
    优化：
        1.加上最大平均访问次数限制：
            防止某一个缓存的访问频次无限增加
            旧的热点缓存不再被访问了，也能被老化
            一定程度上对新加入的缓存进行了保护
        2.HashLFUCache
*/



template <typename Key, typename Value>
class KLfuCache;

// 专门用来存储相同访问频率的节点
template <typename Key, typename Value>
class FreqList
{
private:
    struct Node
    {
        int freq; // 访问频次
        Key key;
        Value value;
        std::weak_ptr<Node> pre; // 上一节点改为weakptr打破引用循环
        std::shared_ptr<Node> next;

        Node() : freq(1), next(nullptr) {}
        Node(Key key, Value value)
            : freq(1), key(key), value(value), next(nullptr) {}
    };

    using NodePtr = std::shared_ptr<Node>;
    int freq_;     // 这个链表代表的频率值（比如这个链表就是专门存 freq=3 的节点）
    NodePtr head_; // 虚拟头节点
    NodePtr tail_;

public:
    // 构造函数：初始化一个频率为 n 的链表
    explicit FreqList(int n) : freq_(n)
    {
        head_ = std::make_shared<Node>();
        tail_ = std::make_shared<Node>();
        head_->next = tail_;
        tail_->pre = head_;
    }

    bool isEmpty() const
    {
        return head_->next == tail_;
    }

    // 添加节点管理方法(尾插法)
    //  为什么要加在尾部？为了在频率相同时，配合 LRU 策略（淘汰最老的）
    void addNode(NodePtr node)
    {
        if (!node || !head_ || !tail_)
            return;
        node->pre = tail_->pre;
        node->next = tail_;
        tail_->pre.lock()->next = node;
        tail_->pre = node;
    }

    // 移除节点
    void removeNode(NodePtr node)
    {
        if (!node || !head_ || !tail_)
            return;
        if (node->pre.expired() || !node->next)
            return;

        auto pre = node->pre.lock();
        pre->next = node->next;
        node->next->pre = pre;
        node->next = nullptr;
    }

    NodePtr getFirstNode() const { return head_->next; }

    friend class KLfuCache<Key, Value>;
};

// 这个是核心，它管理所有的 FreqList（频率桶）。
template <typename Key, typename Value>
class KLfuCache : public CachePolicy<Key, Value>
{
public:
    using Node = typename FreqList<Key, Value>::Node;
    using NodePtr = std::shared_ptr<Node>;
    using NodeMap = std::unordered_map<Key, NodePtr>; // key->节点指针

    KLfuCache(int capacity, int maxAverageNum = 1000000)
        : capacity_(capacity), minFreq_(INT8_MAX), maxAverageNum_(maxAverageNum), curAverageNum_(0), curTotalNum_(0)
    {
    }
    ~KLfuCache() override = default;

    void put(Key key, Value value) override
    {
        if (capacity_ == 0)
            return;

        std::lock_guard<std::mutex> lock(mutex_);
        auto it = nodeMap_.find(key);
        if (it != nodeMap_.end())
        {
            // 重置其value值
            it->second->value = value;
            // 找到了直接调整就好了，不用再去get中在找一遍
            getInternal(it->second, value); // 调用内部方法，增加访问频率
            return;
        }
        // 情况2：Key 不存在
        putInternal(key, value);
    }

    // value值为传出参数
    bool get(Key key, Value &value) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = nodeMap_.find(key);
        if (it != nodeMap_.end())
        {
            // 找到了，处理频率并返回值
            getInternal(it->second, value);
            return true;
        }
        return false;
    }

    Value get(Key key) override
    {
        Value value;
        get(key, value);
        return value;
    }

    // 清空缓存，回收资源
    void purge()
    {
        nodeMap_.clear();
        freqToFreqList_.clear();
    }

private:
    void putInternal(Key key, Value value);       // 添加缓存
    void getInternal(NodePtr node, Value &value); // 获取缓存

    void kickOut(); // 移除缓存中的过期数据

    void removeFromFreqList(NodePtr node); // 从频率列表中移除节点
    void addToFreqList(NodePtr node);      // 添加到频率列表

    void addFreqNum();              // 增加平均访问等频率
    void decreaseFreqNum(int num);  // 减少平均访问等频率
    void handleOverMaxAverageNum(); // 处理当前平均访问频率超过上限的情况
    void updateMinFreq();

private:
    int capacity_;      // 缓存容量
    int minFreq_;       // 最小访问频次（用于找到最小访问频次节点）
    int maxAverageNum_; // 最大平均访问频次
    int curAverageNum_; // 当前平均访问频次
    int curTotalNum_;   // 当前访问所有缓存次数总数
    std::mutex mutex_;
    NodeMap nodeMap_;                                                // Key 到 缓存节点的映射
    //std::unordered_map<int, FreqList<Key, Value> *> freqToFreqList_; 
    std::unordered_map<int, std::unique_ptr<FreqList<Key, Value>>> freqToFreqList_;// 访问频次到该频次链表的映射
};


// 添加缓存
template<typename Key,typename Value>
void KLfuCache<Key,Value>::putInternal(Key key, Value value)       
{
    //如果不在缓存中，则需要判断缓存是否已满
    if(nodeMap_.size() == capacity_)
    {
        //缓存已满，删除最不常访问的节点，更新当前平均访问频次和总访问频次
        kickOut();
    }

    //创建新节点，将新节点添加进入，更新最小访问频次
    NodePtr node = std::make_shared<Node>(key,value);
    nodeMap_[key] = node;
    addToFreqList(node);// 加入频率为 1 的桶
    addFreqNum();
    minFreq_ = std::min(minFreq_,1);
}

// 获取缓存
template<typename Key,typename Value>
void KLfuCache<Key,Value>::getInternal(NodePtr node, Value &value) 
{
    //找到之后需要将其从低访问频次的链表中删除，并且添加到+1的访问频次链表中，
    //访问频次+1,然后把value值返回
    value = node->value;

    //从原有访问频次的链表中删除节点
    removeFromFreqList(node);
    node->freq++;
    addToFreqList(node);
    
    //如果当前node的访问频次等于minFreq+1,并且其前去链表为空，则说明，
    //freqToFreqList_[node->freq - 1]链表因node节点迁移已经空了，需要更新最小访问频次
    if(node->freq - 1 == minFreq_ && freqToFreqList_[node->freq - 1]->isEmpty())
        minFreq_++;
    
    //总访问频次和当前平均访问频次都随之增加
    addFreqNum();
}

// 移除缓存中的过期数据
template<typename Key,typename Value>
void KLfuCache<Key,Value>::kickOut()
{
    // 1. 找到频率最小的那个桶（minFreq_）
    // 2. 拿到那个桶里的第一个节点（getFirstNode）
    // 注意：因为新节点加在尾部，所以头部的节点是这个频率下“最老”的
    NodePtr node = freqToFreqList_[minFreq_]->getFirstNode();
    removeFromFreqList(node);// 3. 从桶里删掉
    nodeMap_.erase(node->key);// 4. 从哈希表里删掉
    decreaseFreqNum(node->freq);// 5. 更新统计信息
}

// 从频率列表中移除节点
template<typename Key,typename Value>
void KLfuCache<Key,Value>::removeFromFreqList(NodePtr node)
{
    //检查节点是否为空
    if(!node) return;

    auto freq = node->freq;
    freqToFreqList_[freq]->removeNode(node);
}

 // 添加到频率列表
template<typename Key,typename Value>
void KLfuCache<Key,Value>::addToFreqList(NodePtr node)
{
    //检查节点是否为空
    if(!node) return;

    //添加进入相应的频次链表前需要判断该频次链表是否存在
    auto freq = node->freq;
    if(freqToFreqList_.find(node->freq) == freqToFreqList_.end())
    {
        //不存在则创建
        //freqToFreqList_[node->freq] = new FreqList<Key,Value>(node->freq);
        freqToFreqList_[node->freq] = std::make_unique<FreqList<Key,Value>>(node->freq);
    }
    freqToFreqList_[freq]->addNode(node);
}  


// 增加平均访问等频率
template<typename Key,typename Value>
void KLfuCache<Key,Value>::addFreqNum()
{
    curTotalNum_++;
    if(nodeMap_.empty())
        curAverageNum_ = 0;
    else
        curAverageNum_ = curTotalNum_ / nodeMap_.size();

    if(curAverageNum_ > maxAverageNum_)
    {
        handleOverMaxAverageNum();
    }
}   


// 减少平均访问等频率
template<typename Key,typename Value>
void KLfuCache<Key,Value>::decreaseFreqNum(int num)
{
    //减少平均访问频次和总访问频次
    curTotalNum_ -= num;
    if(nodeMap_.empty())
        curAverageNum_ = 0;
    else 
        curAverageNum_ = curTotalNum_ / nodeMap_.size();
} 



// 处理当前平均访问频率超过上限的情况
template<typename Key,typename Value>
void KLfuCache<Key,Value>::handleOverMaxAverageNum()
{
    if(nodeMap_.empty()) return;

    //当前平均访问频次已经超过了最大平均访问频次，所有节点的访问频次 -(maxAverageNum_ / 2)
    for(auto it = nodeMap_.begin();it != nodeMap_.end();++it)
    {
        //检查节点是否为空
        if(!it->second)
            continue;
        
        NodePtr node = it->second;
        
        //先从当前频率链表中移除
        removeFromFreqList(node);

        //减少频率
        node->freq -= maxAverageNum_ / 2;
        if(node->freq < 1) node->freq = 1;

        //添加到新的频率链表
        addToFreqList(node);
    }

    //更新最小频率
    updateMinFreq();
}


template<typename Key,typename Value>
void KLfuCache<Key,Value>::updateMinFreq()
{
    minFreq_ = INT8_MAX;
    for(const auto& pair : freqToFreqList_)
    {
        //检查频率桶的指针是否存在
        //检查指针是否指向空（有些频率桶的数据已经被移完了）
        if(pair.second && !pair.second->isEmpty())
        {
            minFreq_ = std::min(minFreq_,pair.first);
        }  
    }

    //说明所有的桶都是空的
    if(minFreq_ == INT8_MAX)
        minFreq_ = 1;
}

/*
HashLfuCache：
    将缓存分片，每次get/put时，县通过key找到对应的lfu分片，然后调用对应分片上的get/put方法
*/
template<typename Key,typename Value>
class KHashLfuCache
{
public:
    KHashLfuCache(size_t capacity,int sliceNum,int maxAverageNum = 10)
        :sliceNum_(sliceNum > 0 ? sliceNum : std::thread::hardware_concurrency())
        ,capacity_(capacity)
        {
            size_t sliceSize = std::ceil(capacity_ / static_cast<double>(sliceNum_));//每个分片的容量
            for(int i = 0;i < sliceNum_;++i)
            {
                lfuSliceCache_.emplace_back(new KLfuCache<Key,Value>(sliceSize,maxAverageNum));
            }
        }

    void put(Key key,Value value)
    {
        //根据Key找出对应的lfu分片
        size_t sliceIndex = Hash(key) % sliceNum_;
        lfuSliceCache_[sliceIndex]->put(key,value);
    }

    void get(Key key,Value& value)
    {
        size_t sliceIndex = Hash(key) % sliceNum_;
        lfuSliceCache_[sliceIndex]->get(key,value);
    }

    Value get(Key key)
    {
        Value value;
        get(key,value);
        return value;
    }

    //清除缓存
    void purge()
    {
        for(auto& lfuSliceCache : lfuSliceCache_)
        {
            lfuSliceCache->purge();
        }
    }

private:
    size_t Hash(Key key)
    {
        std::hash<Key> hashFunc;
        return hashFunc(key);
    }
private:
    size_t capacity_;//缓存总容量
    int sliceNum_;//缓存分片数量
    std::vector<std::unique_ptr<KLfuCache<Key,Value>>> lfuSliceCache_;//缓存luf分片容器
};