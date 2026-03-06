#pragma once
#include "Arena.h"
#include <cstddef>
#include <cassert>
#include <vector>
#include <memory>
#include <cstring>

namespace mempool
{

    /**
     * FreeChunk：空闲链表节点
     * 直接复用已释放内存头部存储 next 指针，零额外开销
     * （释放后该内存对用户不可见，所以可以安全覆写）
     */
    struct FreeChunk
    {
        FreeChunk *next;
    };

    /**
     * MemoryPool：主控内存池
     *
     * 设计分三层：
     *   1. FreeList（分桶空闲链表）：O(1) 分配 / 归还
     *   2. Arena（大块内存仓库）：批量切块填充 FreeList
     *   3. OS malloc：Arena 用完才调用
     *
     * 大小限制：
     *   <= MAX_BYTES (512B)：走池化分配
     *   >  MAX_BYTES       ：直接 ::malloc / ::free
     *
     * 线程安全：本实现不加锁，配合 thread_local 使用
     */
    class MemoryPool
    {
    public:
        // ── 策略常量 ──────────────────────────────────
        static constexpr size_t ALIGN = 8;                      // 对齐粒度
        static constexpr size_t MAX_BYTES = 512;                // 池化上限
        static constexpr size_t BUCKET_NUM = MAX_BYTES / ALIGN; // 64 个桶
        static constexpr size_t ARENA_SIZE = 4096;              // 每次向 OS 申请 4KB
        static constexpr int BATCH_NUM = 20;                    // 每次 refill 切出的块数

        MemoryPool()
        {
            for (auto &b : _buckets)
                b = nullptr;
            _arenas.reserve(16);
            // 预先申请第一块 Arena
            _arenas.emplace_back(std::make_unique<Arena>(ARENA_SIZE));
        }

        ~MemoryPool() = default;

        MemoryPool(const MemoryPool &) = delete;
        MemoryPool &operator=(const MemoryPool &) = delete;

        // ── 核心接口 ──────────────────────────────────

        /**
         * 分配 bytes 字节内存，返回对齐后的指针
         */
        void *allocate(size_t bytes)
        {
            if (bytes == 0)
                bytes = 1;

            if (bytes > MAX_BYTES)
            {
                // 大块：直接走系统，不经过池
                ++_large_alloc_count;
                return ::malloc(bytes);
            }

            ++_alloc_count;
            size_t aligned = roundUp(bytes);

            // ① 先查空闲链表
            void *ptr = popFreeList(aligned);
            if (ptr)
                return ptr;

            // ② 链表空：向 Arena 批量 refill，然后取一块
            return refill(aligned);
        }

        /**
         * 归还 bytes 字节的内存块 ptr
         * 调用者必须保证 bytes 与 allocate 时传入的大小一致
         */
        void deallocate(void *ptr, size_t bytes)
        {
            if (!ptr)
                return;
            if (bytes == 0)
                bytes = 1;

            if (bytes > MAX_BYTES)
            {
                ::free(ptr);
                ++_large_free_count;
                return;
            }

            ++_free_count;
            pushFreeList(roundUp(bytes), ptr);
        }

        // ── 统计接口 ──────────────────────────────────
        size_t allocCount() const { return _alloc_count; }
        size_t freeCount() const { return _free_count; }
        size_t largeAllocCount() const { return _large_alloc_count; }
        size_t arenaCount() const { return _arenas.size(); }

        size_t freeListCount() const
        {
            size_t n = 0;
            for (auto *b : _buckets)
            {
                for (auto *c = b; c; c = c->next)
                    ++n;
            }
            return n;
        }

        // ── 工具函数（public 供测试验证）────────────
        static size_t roundUp(size_t bytes)
        {
            return (bytes + ALIGN - 1) & ~(ALIGN - 1);
        }
        static size_t bucketIndex(size_t aligned_bytes)
        {
            assert(aligned_bytes >= ALIGN && aligned_bytes <= MAX_BYTES);
            return aligned_bytes / ALIGN - 1;
        }

    private:
        // ── FreeList 操作 ────────────────────────────

        void pushFreeList(size_t aligned, void *ptr)
        {
            size_t idx = bucketIndex(aligned);
            auto *chunk = static_cast<FreeChunk *>(ptr);
            chunk->next = _buckets[idx];
            _buckets[idx] = chunk;
        }

        void *popFreeList(size_t aligned)
        {
            size_t idx = bucketIndex(aligned);
            auto *chunk = _buckets[idx];
            if (!chunk)
                return nullptr;
            _buckets[idx] = chunk->next;
            return chunk;
        }

        // ── Refill：向 Arena 批量切块，填入 FreeList ─

        void *refill(size_t aligned)
        {
            // 尝试从当前 Arena 切 BATCH_NUM 块
            std::vector<void *> blocks;
            blocks.reserve(BATCH_NUM);

            for (int i = 0; i < BATCH_NUM; ++i)
            {
                void *p = _arenas.back()->allocate(aligned);
                if (!p)
                    break;
                blocks.push_back(p);
            }

            if (blocks.empty())
            {
                // 当前 Arena 不够，申请新 Arena
                size_t arena_size = std::max(ARENA_SIZE, aligned * BATCH_NUM);
                _arenas.emplace_back(std::make_unique<Arena>(arena_size));
                for (int i = 0; i < BATCH_NUM; ++i)
                {
                    void *p = _arenas.back()->allocate(aligned);
                    if (!p)
                        break;
                    blocks.push_back(p);
                }
            }

            if (blocks.empty())
            {
                // 极端情况：单块比 arena_size 还大，直接 malloc
                return ::malloc(aligned);
            }

            // 第 0 块返回给调用方，其余挂入 FreeList 备用
            void *result = blocks[0];
            for (size_t i = 1; i < blocks.size(); ++i)
            {
                pushFreeList(aligned, blocks[i]);
            }
            return result;
        }

        // ── 成员变量 ─────────────────────────────────
        FreeChunk *_buckets[BUCKET_NUM];             // 分桶空闲链表
        std::vector<std::unique_ptr<Arena>> _arenas; // 大块内存仓库

        // 统计
        size_t _alloc_count = 0;
        size_t _free_count = 0;
        size_t _large_alloc_count = 0;
        size_t _large_free_count = 0;
    };

} // namespace mempool
