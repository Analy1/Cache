
#include<iostream>
#include<cstring>
#include<list>
#include<mutex>
#include<unordered_map>
#include<memory>
#include<thread>
#include"CachePolicy.hpp"
#include<functional>
using namespace std;


/*
LRU：最近最少使用算法：链表头部是"更旧"的数据，尾部是"更新"的数据
    潜在问题：淘汰热点数据，如果有个数据在1h的前59min访问了1w次，后面一分钟没访问，但是有其他数据访问，就会导致这个热点数据被淘汰！
*/

template<typename Key,typename Value> class KLruCache;

template<typename Key,typename Value> 
class KLruNode //存储缓存中的数据项
{
private:
    Key key_;
    Value value_;
    size_t accessCount_;//访问次数
    std::weak_ptr<KLruNode<Key,Value>> prev_;//指向更新的数据
    std::shared_ptr<KLruNode<Key,Value>> next_;//指向更旧的数据

public:
    KLruNode(Key key,Value value)
        :key_(key)
        ,value_(value)
        ,accessCount_(1)
    {}

    //提供必要的访问器
    Key getKey() const {return key_;}
    Value getValue() const {return value_;}
    void setValue(const Value& value){value_ = value;}
    size_t getAccessCount() const {return accessCount_;}
    void incrementAccessCount(){++accessCount_;}

    friend class KLruCache<Key,Value>;
};

template<typename Key,typename Value> 
class KLruCache : public CachePolicy<Key,Value>
{
public:
    using LruNodeType = KLruNode<Key,Value>;
    using NodePtr = std::shared_ptr<LruNodeType>;
    using NodeMap = std::unordered_map<Key,NodePtr>;

    KLruCache(int capacity):capacity_(capacity)
    {
        initializeList();
    }
    ~KLruCache() override = default;

    //添加缓存
    void put(Key key,Value value) override
    {
        if(capacity_ <= 0)
            return;
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = nodeMap_.find(key);
        if(it != nodeMap_.end())
        {
            //如果在当前容器中，则更新value，并调用get方法，代表该数据刚被访问
            updateExistingNode(it->second,value);
            return;
        }
        addNewNode(key,value);
    }

    bool get(Key key,Value& value) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = nodeMap_.find(key);
        if(it != nodeMap_.end())
        {
            //找到了，先把它挪到最新位置
            moveToMostRecent(it->second);
            //返回值
            value = it->second->getValue();
            return true;
        }
        return false;
    }

    Value get(Key key) override
    {
        Value value{};
        get(key,value);
        return value;
    }

    //删除指定元素
    void remove(Key key)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = nodeMap_.find(key);
        if(it != nodeMap_.end())
        {
            removeNode(it->second);
            nodeMap_.erase(it);
        }
    }

private:

    //初始化
    void initializeList()
    {
        //创建首尾虚拟节点
        dummyHead_ = std::make_shared<LruNodeType>(Key(),Value());
        dummyTail_ = std::make_shared<LruNodeType>(Key(),Value());
        dummyHead_->next_ = dummyTail_;
        dummyTail_->prev_ = dummyHead_;

    }

    void updateExistingNode(NodePtr node,const Value& value)
    {
        node->setValue(value);
        moveToMostRecent(node);
    }

    //添加新节点
    void addNewNode(const Key& key,const Value& value)
    {
        //如果满了，先淘汰
        if(nodeMap_.size() >= capacity_)
        {
            evictLeastRecent();
        }
        //创建新节点
        NodePtr newNode = std::make_shared<LruNodeType>(key,value);
        //插入链表尾部（最新）
        insertNode(newNode);
        
        //加入哈希表
        nodeMap_[key] = newNode;
    }

    //将该节点移动到最新的位置
    void moveToMostRecent(NodePtr node)
    {
        removeNode(node);
        insertNode(node);
    }

    //删除节点
    void removeNode(NodePtr node)
    {
        //检查prev_是否有效（没有过期）且next_存在
        //expired三weak_ptr的成员函数，用来检查指向的对象还活着没有
        if(!node->prev_.expired() && node->next_)
        {
            auto prev = node->prev_.lock();//使用lock获取shared_ptr
            prev->next_ = node->next_;
            node->next_->prev_ = prev;
            node->next_ = nullptr;//清空next_指针，彻底断开节点与链表的连接(触发析构)
        }
    }

    //从尾部插入节点
    void insertNode(NodePtr node)
    {
        node->next_ = dummyTail_;
        node->prev_ = dummyTail_->prev_;
        dummyTail_->prev_.lock()->next_ = node;
        dummyTail_->prev_ = node;
    }

    //驱逐最近最少访问
    void evictLeastRecent()
    {
        //头部存储的是旧节点
        NodePtr leastRecent = dummyHead_->next_;
        removeNode(leastRecent);
        nodeMap_.erase(leastRecent->getKey());
    }




private:
    int capacity_;//缓存容量
    NodeMap nodeMap_;//key->node
    std::mutex mutex_;
    NodePtr dummyHead_;//虚拟头节点
    NodePtr dummyTail_;
};


/*
LRU-k：只有数据被访问k次才能被放入缓存中
    LRU-k算法有两个队列，一个是缓存队列，一个是数据历史访问队列
*/
template<typename Key,typename Value>
class KLruKCache : public KLruCache<Key,Value>
{
public:
    KLruKCache(int capacity,int historyCapacity,int k)
        :KLruCache<Key,Value>(capacity)//调用基类构造
        ,historyList_(std::make_unique<KLruCache<Key,size_t>> (historyCapacity))
        ,k_(k)
    {}

    Value get(Key key)
    {
        //首先尝试从主缓存获取数据
        Value value{};
        bool inMainCache = KLruCache<Key,Value>::get(key,value);
        
        //获取并更新访问历史计数
        size_t historyCount = historyList_->get(key);
        historyCount++;
        historyList_->put(key,historyCount);

        //如果数据在主缓存中，直接返回
        if(inMainCache)
        {
            return value;
        }
        
        //如果数据不再主缓存，但访问此书达到了k次
        if(historyCount >= k_)
        {
            //检查是否有历史值记录
            auto it = historyValueMap_.find(key);
            if(it != historyValueMap_.end())
            {
                //有历史值，将其添加到主缓存
                Value storedValue = it->second;

                //从历史记录移除
                historyList_->remove(key);
                historyValueMap_.erase(it);

                //添加到主缓存
                KLruCache<Key,Value>::put(key,storedValue);
            }

            //没有历史值记录，无法添加到缓存，返回默认值
        }
        //数据不在主缓存且不满足添加条件，返回默认值
        return value;
    }

    void put(Key key,Value value)
    {
        //检查记录是否已在主缓存
        Value existingValue{};
        bool inMainCache = KLruCache<Key,Value>::get(key,existingValue);

        if(inMainCache)
        {
            //已在主缓存，直接更新
            KLruCache<Key,Value>::put(key,value);
            return;
        }
        
        //获取并更新访问历史
        size_t historyCount = historyList_->get(key);//如果是第一次访问，它也没在链表里，第一次访问返回0
        historyCount++;
        historyList_->put(key,historyCount);

        //保存值到历史记录映射，供后续get操作使用
        historyValueMap_[key] = value;

        if(historyCount >= k_)
        {
            //达到阈值，添加到主缓存
            historyList_->remove(key);
            historyValueMap_.erase(key);
            KLruCache<Key,Value>::put(key,value);
        }
    }


private:
    int k_;//进入缓存队列的评判标准
    std::unique_ptr<KLruCache<Key,size_t>> historyList_;//访问数据历史记录（value为访问次数）
    std::unordered_map<Key,Value> historyValueMap_;//存储未达到k次访问的数据值
};



/*
HashLru：对LRU进行分片，提高并发使用的性能
    针对大量同步等待操作导致耗时增加的情况，解决方案就是尽量减小临界区。引入hash机制，对全量数据做分片处理，在原有LruCache的基础上形成HashLruCache，以降低查询耗时。
*/

template<typename Key,typename Value>
class KHashLruCaches
{
public:
    KHashLruCaches(size_t capacity,int sliceNum)
        :capacity_(capacity)
        ,sliceNum_(sliceNum > 0 ? sliceNum : std::thread::hardware_concurrency())
    {
        size_t sliceSize = std::ceil(capacity / static_cast<double>(sliceNum_));//获取每一个分片的大小
        for(int i = 0;i < sliceNum_;++i)
        {
            lruSliceCaches_.emplace_back(new KLruCache<Key,Value>(sliceSize));
        }
    }

    void put(Key key,Value value)
    {
        //获取key的哈希值，并计算出对应的分片索引
        size_t sliceIndex = Hash(key) % sliceNum_;
        lruSliceCaches_[sliceIndex]->put(key,value);
    }

    bool get(Key key,Value &value)
    {
        //获取key的hash值，并计算出对应的分片索引
        size_t sliceIndex = Hash(key) % sliceNum_;
        return lruSliceCaches_[sliceIndex]->get(key,value);
    }

    Value get(Key key)
    {
        Value value{};
        //虚函数或string，memset会破坏其内部结构
        //memset(&value,0,sizeof(value));
        get(key,value);
        return value;
    }

private:
    size_t Hash(Key key)
    {
        //将key转换为对应的hash值
        std::hash<Key> hashFunc;
        return hashFunc(key);
    }

private:
    size_t capacity_;//总容量
    int sliceNum_;//切片数量
    std::vector<std::unique_ptr<KLruCache<Key,Value>>> lruSliceCaches_;//切片LRU缓存
};