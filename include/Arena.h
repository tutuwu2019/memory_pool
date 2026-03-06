#pragma once
#include <cstddef>
#include <cstdlib>
#include <stdexcept>

namespace mempool
{

    /**
     * Arena：向 OS 一次性申请一大块内存，用"指针碰撞"方式线性分配子块
     *
     *  _start                   _cur        _end
     *    │                        │            │
     *    ▼                        ▼            ▼
     *    ┌────────────────────────┬────────────┐
     *    │     已分配 (切出子块)   │  剩余空间  │
     *    └────────────────────────┴────────────┘
     *
     * 分配：_cur += bytes  （一次加法，极快）
     * 释放：Arena 整体析构时，一次 ::free(_start)
     */
    class Arena
    {
    public:
        explicit Arena(size_t size)
        {
            _start = static_cast<char *>(::malloc(size));
            if (!_start)
            {
                throw std::bad_alloc();
            }
            _cur = _start;
            _end = _start + size;
        }

        Arena(const Arena &) = delete;
        Arena &operator=(const Arena &) = delete;

        Arena(Arena &&other) noexcept
            : _start(other._start), _cur(other._cur), _end(other._end)
        {
            other._start = other._cur = other._end = nullptr;
        }

        ~Arena()
        {
            if (_start)
                ::free(_start);
        }

        /**
         * 指针碰撞分配，返回 nullptr 表示剩余空间不足
         */
        void *allocate(size_t bytes)
        {
            if (_cur + bytes > _end)
                return nullptr;
            void *ptr = _cur;
            _cur += bytes;
            return ptr;
        }

        size_t remain() const { return static_cast<size_t>(_end - _cur); }
        size_t capacity() const { return static_cast<size_t>(_end - _start); }
        size_t used() const { return static_cast<size_t>(_cur - _start); }

    private:
        char *_start = nullptr;
        char *_cur = nullptr;
        char *_end = nullptr;
    };

} // namespace mempool
