#pragma once
#include "MemoryPool.h"
#include <utility>
#include <new>

namespace mempool
{

    /**
     * PoolGuard<T>：RAII 句柄
     *
     * 负责：
     *   1. 构造时从 MemoryPool 分配内存，并 placement new 构造对象
     *   2. 析构时先调用 ~T()，再将内存归还给 MemoryPool
     *
     * 保证：
     *   - 禁止拷贝（所有权唯一）
     *   - 允许移动（转移所有权）
     *   - 异常安全：构造失败时自动归还内存
     */
    template <typename T>
    class PoolGuard
    {
    public:
        /**
         * 分配内存并原地构造 T
         * 转发任意参数给 T 的构造函数
         */
        template <typename... Args>
        explicit PoolGuard(MemoryPool &pool, Args &&...args)
            : _pool(&pool), _ptr(nullptr)
        {

            // ① 从池中分配原始内存
            void *raw = _pool->allocate(sizeof(T));

            // ② placement new 构造对象（异常安全：若抛异常，手动归还内存）
            try
            {
                _ptr = new (raw) T(std::forward<Args>(args)...);
            }
            catch (...)
            {
                _pool->deallocate(raw, sizeof(T));
                throw;
            }
        }

        // 禁止拷贝
        PoolGuard(const PoolGuard &) = delete;
        PoolGuard &operator=(const PoolGuard &) = delete;

        // 允许移动
        PoolGuard(PoolGuard &&other) noexcept
            : _pool(other._pool), _ptr(other._ptr)
        {
            other._pool = nullptr;
            other._ptr = nullptr;
        }

        PoolGuard &operator=(PoolGuard &&other) noexcept
        {
            if (this != &other)
            {
                reset();
                _pool = other._pool;
                _ptr = other._ptr;
                other._pool = nullptr;
                other._ptr = nullptr;
            }
            return *this;
        }

        /**
         * 析构：先调用 ~T()，再归还内存给池
         * 顺序不能反：析构需要对象还"活着"
         */
        ~PoolGuard() { reset(); }

        // ── 访问接口 ──────────────────────────────────
        T *get() const noexcept { return _ptr; }
        T &operator*() const noexcept { return *_ptr; }
        T *operator->() const noexcept { return _ptr; }
        explicit operator bool() const noexcept { return _ptr != nullptr; }

        /**
         * 提前释放，等价于析构
         */
        void reset() noexcept
        {
            if (_ptr)
            {
                _ptr->~T();                         // ① 先析构
                _pool->deallocate(_ptr, sizeof(T)); // ② 再归还内存
                _ptr = nullptr;
                _pool = nullptr;
            }
        }

        /**
         * 释放所有权（不析构对象，不归还内存）
         * 调用方负责后续管理
         */
        T *release() noexcept
        {
            T *p = _ptr;
            _ptr = nullptr;
            _pool = nullptr;
            return p;
        }

    private:
        MemoryPool *_pool;
        T *_ptr;
    };

    /**
     * 工厂函数，语法糖
     * 用法：auto g = make_pooled<MyObj>(pool, arg1, arg2);
     */
    template <typename T, typename... Args>
    PoolGuard<T> make_pooled(MemoryPool &pool, Args &&...args)
    {
        return PoolGuard<T>(pool, std::forward<Args>(args)...);
    }

} // namespace mempool
