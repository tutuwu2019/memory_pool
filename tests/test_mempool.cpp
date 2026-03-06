#include <gtest/gtest.h>
#include "MemoryPool.h"
#include "PoolGuard.h"

#include <vector>
#include <string>
#include <cstring>
#include <thread>
#include <chrono>

using namespace mempool;

// ════════════════════════════════════════════════════════════
// 辅助：带生命周期追踪的测试对象
// ════════════════════════════════════════════════════════════
struct TrackedObj
{
    int value;
    float extra;

    static int s_construct_count;
    static int s_destruct_count;

    TrackedObj(int v = 0, float e = 0.f) : value(v), extra(e)
    {
        ++s_construct_count;
    }
    ~TrackedObj()
    {
        ++s_destruct_count;
    }
    static void reset() { s_construct_count = s_destruct_count = 0; }
};
int TrackedObj::s_construct_count = 0;
int TrackedObj::s_destruct_count = 0;

// ════════════════════════════════════════════════════════════
// 1. Arena 测试
// ════════════════════════════════════════════════════════════
TEST(ArenaTest, BasicAllocate)
{
    Arena arena(64);
    EXPECT_EQ(arena.capacity(), 64u);
    EXPECT_EQ(arena.used(), 0u);
    EXPECT_EQ(arena.remain(), 64u);

    void *p1 = arena.allocate(16);
    ASSERT_NE(p1, nullptr);
    EXPECT_EQ(arena.used(), 16u);
    EXPECT_EQ(arena.remain(), 48u);

    void *p2 = arena.allocate(48);
    ASSERT_NE(p2, nullptr);
    EXPECT_EQ(arena.used(), 64u);
    EXPECT_EQ(arena.remain(), 0u);

    // 空间耗尽，返回 nullptr
    void *p3 = arena.allocate(1);
    EXPECT_EQ(p3, nullptr);
}

TEST(ArenaTest, AddressesAreContiguous)
{
    Arena arena(128);
    char *p1 = static_cast<char *>(arena.allocate(32));
    char *p2 = static_cast<char *>(arena.allocate(32));
    // 两次分配结果应相差恰好 32 字节（线性连续）
    EXPECT_EQ(p2 - p1, 32);
}

TEST(ArenaTest, MoveSemantics)
{
    Arena a1(256);
    void *p = a1.allocate(64);
    ASSERT_NE(p, nullptr);

    Arena a2(std::move(a1));
    EXPECT_EQ(a2.used(), 64u);
    // 移动后 a1 已清空，不要再使用 a1
}

// ════════════════════════════════════════════════════════════
// 2. MemoryPool 基本功能测试
// ════════════════════════════════════════════════════════════
TEST(MemoryPoolTest, RoundUp)
{
    EXPECT_EQ(MemoryPool::roundUp(1), 8u);
    EXPECT_EQ(MemoryPool::roundUp(8), 8u);
    EXPECT_EQ(MemoryPool::roundUp(9), 16u);
    EXPECT_EQ(MemoryPool::roundUp(16), 16u);
    EXPECT_EQ(MemoryPool::roundUp(17), 24u);
    EXPECT_EQ(MemoryPool::roundUp(512), 512u);
}

TEST(MemoryPoolTest, BucketIndex)
{
    EXPECT_EQ(MemoryPool::bucketIndex(8), 0u);
    EXPECT_EQ(MemoryPool::bucketIndex(16), 1u);
    EXPECT_EQ(MemoryPool::bucketIndex(512), 63u);
}

TEST(MemoryPoolTest, AllocateAndDeallocateSmall)
{
    MemoryPool pool;

    void *p = pool.allocate(32);
    ASSERT_NE(p, nullptr);

    // 写入数据验证可用
    std::memset(p, 0xAB, 32);
    auto *bytes = static_cast<uint8_t *>(p);
    for (int i = 0; i < 32; ++i)
    {
        EXPECT_EQ(bytes[i], 0xAB);
    }

    pool.deallocate(p, 32);
    EXPECT_EQ(pool.freeCount(), 1u);
}

TEST(MemoryPoolTest, ReuseFromFreeList)
{
    MemoryPool pool;

    // 第一次分配
    void *p1 = pool.allocate(64);
    ASSERT_NE(p1, nullptr);
    pool.deallocate(p1, 64);

    // 第二次分配同规格，应复用 p1（从 FreeList 取出）
    void *p2 = pool.allocate(64);
    EXPECT_EQ(p1, p2); // 地址相同 → 复用成功

    pool.deallocate(p2, 64);
}

TEST(MemoryPoolTest, BatchRefill)
{
    MemoryPool pool;

    // 首次分配会触发 refill，BATCH_NUM=20，预分配 20 块
    // 分配第一块后，FreeList 中应有 19 块
    void *p = pool.allocate(16);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(pool.freeListCount(), 19u);

    pool.deallocate(p, 16);
    EXPECT_EQ(pool.freeListCount(), 20u);
}

TEST(MemoryPoolTest, LargeAllocBypass)
{
    MemoryPool pool;

    // 大于 MAX_BYTES，直接走系统 malloc
    void *p = pool.allocate(1024);
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(pool.largeAllocCount(), 1u);

    pool.deallocate(p, 1024);
}

TEST(MemoryPoolTest, MultipleArenas)
{
    MemoryPool pool;

    // 大量小块分配，超出第一个 Arena，触发创建新 Arena
    constexpr int N = 500;
    std::vector<void *> ptrs;
    ptrs.reserve(N);
    for (int i = 0; i < N; ++i)
    {
        ptrs.push_back(pool.allocate(64));
    }
    // 至少有 2 个 Arena（第一个 4KB=64块，500>64）
    EXPECT_GE(pool.arenaCount(), 2u);

    for (auto *p : ptrs)
        pool.deallocate(p, 64);
    EXPECT_EQ(pool.freeCount(), static_cast<size_t>(N));
}

TEST(MemoryPoolTest, AllocZeroBytes)
{
    MemoryPool pool;
    // 0 字节应视为 1 字节，不崩溃
    void *p = pool.allocate(0);
    ASSERT_NE(p, nullptr);
    pool.deallocate(p, 0);
}

TEST(MemoryPoolTest, AllocCount)
{
    MemoryPool pool;
    pool.allocate(8);
    pool.allocate(16);
    pool.allocate(1024); // large
    EXPECT_EQ(pool.allocCount(), 2u);
    EXPECT_EQ(pool.largeAllocCount(), 1u);
}

// ════════════════════════════════════════════════════════════
// 3. PoolGuard RAII 测试
// ════════════════════════════════════════════════════════════
TEST(PoolGuardTest, ConstructAndDestruct)
{
    TrackedObj::reset();
    MemoryPool pool;
    {
        auto g = make_pooled<TrackedObj>(pool, 42, 3.14f);
        EXPECT_TRUE(g);
        EXPECT_EQ(g->value, 42);
        EXPECT_FLOAT_EQ(g->extra, 3.14f);
        EXPECT_EQ(TrackedObj::s_construct_count, 1);
        EXPECT_EQ(TrackedObj::s_destruct_count, 0);
    }
    // 离开作用域：析构函数自动调用
    EXPECT_EQ(TrackedObj::s_construct_count, 1);
    EXPECT_EQ(TrackedObj::s_destruct_count, 1);
}

TEST(PoolGuardTest, MoveTransfersOwnership)
{
    TrackedObj::reset();
    MemoryPool pool;

    auto g1 = make_pooled<TrackedObj>(pool, 100);
    EXPECT_TRUE(g1);

    auto g2 = std::move(g1); // 移动所有权
    EXPECT_FALSE(g1);        // g1 已失去所有权
    EXPECT_TRUE(g2);
    EXPECT_EQ(g2->value, 100);

    // g2 析构 → 对象析构一次
    g2.reset();
    EXPECT_EQ(TrackedObj::s_destruct_count, 1);
}

TEST(PoolGuardTest, ResetExplicit)
{
    TrackedObj::reset();
    MemoryPool pool;

    auto g = make_pooled<TrackedObj>(pool, 7);
    g.reset(); // 提前释放
    EXPECT_EQ(TrackedObj::s_destruct_count, 1);
    EXPECT_FALSE(g);

    // 析构 g 时不会再次释放（防止 double free）
}

TEST(PoolGuardTest, MemoryReturnedToPool)
{
    MemoryPool pool;
    void *first_addr = nullptr;
    {
        auto g = make_pooled<TrackedObj>(pool, 1);
        first_addr = g.get();
    }
    // 归还后再次分配同规格，应得到同一地址（FreeList 复用）
    auto g2 = make_pooled<TrackedObj>(pool, 2);
    EXPECT_EQ(static_cast<void *>(g2.get()), first_addr);
}

TEST(PoolGuardTest, ExceptionSafetyInConstructor)
{
    struct ThrowOnConstruct
    {
        ThrowOnConstruct() { throw std::runtime_error("construct failed"); }
        ~ThrowOnConstruct() {}
    };

    MemoryPool pool;
    size_t free_before = pool.freeCount();

    EXPECT_THROW(
        make_pooled<ThrowOnConstruct>(pool),
        std::runtime_error);

    // 构造失败时，内存应已归还，free_count 增加 1
    EXPECT_EQ(pool.freeCount(), free_before + 1);
}

// ════════════════════════════════════════════════════════════
// 4. 压力测试（基本性能验证）
// ════════════════════════════════════════════════════════════
TEST(MemoryPoolTest, StressAllocDealloc)
{
    MemoryPool pool;
    constexpr int ROUNDS = 10000;
    std::vector<void *> ptrs;
    ptrs.reserve(ROUNDS);

    // 批量分配
    for (int i = 0; i < ROUNDS; ++i)
    {
        size_t sz = (i % 64 + 1) * 8; // 8~512 字节，覆盖所有桶
        ptrs.push_back(pool.allocate(sz));
        ASSERT_NE(ptrs.back(), nullptr);
    }

    // 写入验证（不越界崩溃即通过）
    for (int i = 0; i < ROUNDS; ++i)
    {
        size_t sz = (i % 64 + 1) * 8;
        std::memset(ptrs[i], i & 0xFF, sz);
    }

    // 批量释放
    for (int i = 0; i < ROUNDS; ++i)
    {
        size_t sz = (i % 64 + 1) * 8;
        pool.deallocate(ptrs[i], sz);
    }

    EXPECT_EQ(pool.allocCount(), static_cast<size_t>(ROUNDS));
    EXPECT_EQ(pool.freeCount(), static_cast<size_t>(ROUNDS));
}

TEST(MemoryPoolTest, PoolVsSystemMallocTiming)
{
    constexpr int N = 100000;

    // 系统 malloc 耗时
    auto t1 = std::chrono::high_resolution_clock::now();
    std::vector<void *> sys_ptrs(N);
    for (int i = 0; i < N; ++i)
        sys_ptrs[i] = ::malloc(64);
    for (int i = 0; i < N; ++i)
        ::free(sys_ptrs[i]);
    auto t2 = std::chrono::high_resolution_clock::now();
    auto sys_us = std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count();

    // 内存池耗时
    MemoryPool pool;
    auto t3 = std::chrono::high_resolution_clock::now();
    std::vector<void *> pool_ptrs(N);
    for (int i = 0; i < N; ++i)
        pool_ptrs[i] = pool.allocate(64);
    for (int i = 0; i < N; ++i)
        pool.deallocate(pool_ptrs[i], 64);
    auto t4 = std::chrono::high_resolution_clock::now();
    auto pool_us = std::chrono::duration_cast<std::chrono::microseconds>(t4 - t3).count();

    std::cout << "\n[Timing] system malloc: " << sys_us << " us\n"
              << "[Timing] memory pool:   " << pool_us << " us\n"
              << "[Timing] speedup:       " << (sys_us > 0 ? sys_us / std::max(pool_us, static_cast<decltype(pool_us)>(1)) : 0)
              << "x\n";

    // 池不应比系统慢太多（宽松断言，CI 环境差异大）
    EXPECT_LT(pool_us, sys_us * 10);
}
