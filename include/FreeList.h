#pragma once
#include <cstddef>
#include <cassert>

namespace mempool
{

    /**
     * 空闲链表节点
     * 直接复用已释放内存的头部存储 next 指针，零额外开销
     */
    struct FreeChunk
    {
        FreeChunk *next;
    };

    /**
     * 分桶空闲链表
     * 按对齐大小分为 BUCKET_NUM 个桶，每个桶是一条单链表
     *
     * 桶下标映射：
     *   8B  → bucket[0]
     *   16B → bucket[1]
     *   24B → bucket[2]
     *   ...
     *   512B→ bucket[63]
     */
    class FreeList
    {
    public:
        static constexpr size_t ALIGN = 8;
        static constexpr size_t MAX_BYTES = 512;
        static constexpr size_t BUCKET_NUM = MAX_BYTES / ALIGN; // 64 个桶

        FreeList()
        {
            for (auto &b : _buckets)
                b = nullptr;
        }

        /**
         * 向上对齐到 ALIGN 的倍数
         * 例：13 → 16，17 → 24
         */
        static size_t roundUp(size_t bytes)
        {
            return (bytes + ALIGN - 1) & ~(ALIGN - 1);
        }

        /**
         * 计算桶下标
         */
        static size_t bucketIndex(size_t bytes)
        {
            return roundUp(bytes) / ALIGN - 1;
        }

        /**
         * 将内存块归还到对应桶（头插法，O(1)）
         */
        void push(size_t bytes, void *ptr)
        {
            assert(ptr != nullptr);
            size_t idx = bucketIndex(bytes);
            assert(idx < BUCKET_NUM);
            auto *chunk = static_cast<FreeChunk *>(ptr);
            chunk->next = _buckets[idx];
            _buckets[idx] = chunk;
            ++_count;
        }

        /**
         * 从对应桶取出一块内存（摘链，O(1)）
         * 返回 nullptr 表示该桶为空
         */
        void *pop(size_t bytes)
        {
            size_t idx = bucketIndex(bytes);
            assert(idx < BUCKET_NUM);
            auto *chunk = _buckets[idx];
            if (!chunk)
                return nullptr;
            _buckets[idx] = chunk->next;
            --_count;
            return chunk;
        }

        /**
         * 当前桶中空闲块总数（用于统计）
         */
        size_t count() const { return _count; }

    private:
        FreeChunk *_buckets[BUCKET_NUM];
        size_t _count = 0;
    };

} // namespace mempool
