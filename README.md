# memory_pool

一个用纯 C++17 实现的轻量级内存池，无外部依赖，header-only。

---

## 设计目标

| 目标 | 说明 |
|------|------|
| **高速分配** | 小块（≤ 512 B）O(1) 分配 / 归还，无系统调用 |
| **低碎片** | 按 8 B 粒度对齐分桶，同规格块集中管理 |
| **零额外内存** | 空闲块复用自身头部存储链表指针 |
| **RAII 友好** | `PoolGuard<T>` 自动构造 / 析构 + 归还内存 |
| **可观测** | 内置分配次数、大块次数、Arena 数量等统计接口 |

---

## 架构总览

```
┌─────────────────────────────────────────────────────┐
│                      调用方                          │
└──────────────┬──────────────────────────────────────┘
               │ allocate(bytes) / deallocate(ptr, bytes)
┌──────────────▼──────────────────────────────────────┐
│                    MemoryPool                        │
│                                                      │
│  ① bytes > 512B  ──────────────→  ::malloc / ::free │
│                                                      │
│  ② bytes ≤ 512B                                      │
│     ┌──────────────────────────────────────────┐    │
│     │  FreeList（64 个分桶单链表）              │    │
│     │  bucket[0]=8B  bucket[1]=16B … [63]=512B │    │
│     └───────────┬──────────────────────────────┘    │
│                 │ 桶为空时 refill（批量补充 20 块）   │
│     ┌───────────▼──────────────────────────────┐    │
│     │  Arena 链（每块 4 KB，线性指针碰撞分配）  │    │
│     │  Arena 满时自动向 OS 申请新 Arena         │    │
│     └──────────────────────────────────────────┘    │
└─────────────────────────────────────────────────────┘
```

---

## 文件结构

```
memory_pool/
├── include/
│   ├── Arena.h        # 线性分配器：向 OS 申请大块，指针碰撞切片
│   ├── FreeList.h     # 分桶空闲链表（独立可用）
│   ├── MemoryPool.h   # 主控内存池（整合 Arena + FreeList）
│   └── PoolGuard.h    # RAII 句柄：make_pooled<T>(pool, args...)
├── tests/
│   └── test_mempool.cpp  # Google Test 单元测试（覆盖所有组件）
├── CMakeLists.txt
└── README.md
```

---

## 核心组件

### `Arena`

向系统一次性申请一大块内存（默认 4 KB），用**指针碰撞**方式线性分配子块。

```
_start                _cur         _end
  │                    │             │
  ▼                    ▼             ▼
  ┌────────────────────┬─────────────┐
  │   已分配（子块）    │   剩余空间  │
  └────────────────────┴─────────────┘
```

- 分配：`_cur += bytes`，一次加法，极快  
- 释放：Arena 整体析构时，一次 `::free(_start)`

```cpp
Arena arena(4096);
void *p = arena.allocate(64); // O(1)
// arena 析构时自动 free
```

---

### `FreeList`

64 个桶的分桶单链表，按 8 B 粒度对齐：

| 桶下标 | 块大小 |
|--------|--------|
| 0 | 8 B |
| 1 | 16 B |
| … | … |
| 63 | 512 B |

- `push(bytes, ptr)`：头插，O(1)  
- `pop(bytes)`：摘链，O(1)  
- **零额外内存**：复用空闲块头部 8 字节存储 `next` 指针

---

### `MemoryPool`

整合 Arena + FreeList 的主控类，三层分配策略：

```
allocate(bytes)
    │
    ├─ bytes > 512B ──→ ::malloc（直接系统调用）
    │
    └─ bytes ≤ 512B
         │
         ├─ FreeList[桶] 非空 ──→ O(1) 弹出返回
         │
         └─ FreeList 为空 ──→ refill：从 Arena 批量切 20 块
                                 └─ Arena 不足 ──→ 新建 Arena（自动扩容）
```

**统计接口：**

```cpp
pool.allocCount()      // 小块分配次数
pool.freeCount()       // 小块归还次数
pool.largeAllocCount() // 大块（>512B）分配次数
pool.arenaCount()      // 当前 Arena 块数量
pool.freeListCount()   // FreeList 中当前空闲块总数
```

---

### `PoolGuard<T>`

类似 `unique_ptr` 的 RAII 句柄，自动管理对象生命周期：

```cpp
MemoryPool pool;

// 分配内存 + placement new 构造
auto guard = make_pooled<MyObject>(pool, arg1, arg2);

guard->method();   // 像指针一样使用
(*guard).field;

// 离开作用域：先调用 ~MyObject()，再将内存归还给 pool
```

- 禁止拷贝，允许移动（所有权唯一）  
- `reset()` 提前释放  
- `release()` 转让所有权（不析构、不归还）  
- 构造函数异常安全：T 构造失败时自动归还已分配内存

---

## 快速上手

### 环境要求

- C++17 编译器（GCC 8+ / Clang 7+ / MSVC 2019+）
- CMake 3.14+
- Google Test（系统已安装，或通过包管理器安装）

macOS 安装 GoogleTest：
```bash
brew install googletest
```

Ubuntu 安装 GoogleTest：
```bash
sudo apt install libgtest-dev
```

### 构建与测试

```bash
git clone https://github.com/<your-username>/memory_pool.git
cd memory_pool
cmake -B build
cmake --build build
cd build && ctest --output-on-failure
```

### 直接使用（header-only）

只需将 `include/` 目录加入项目头文件搜索路径，无需编译任何库文件：

```cpp
#include "MemoryPool.h"
#include "PoolGuard.h"

using namespace mempool;

int main() {
    MemoryPool pool;

    // ── 原始接口 ─────────────────────────────
    void *p = pool.allocate(64);
    // ... 使用 p ...
    pool.deallocate(p, 64);

    // ── RAII 接口 ────────────────────────────
    auto obj = make_pooled<std::string>(pool, "hello");
    // obj 离开作用域时自动析构并归还内存
}
```

---

## 测试覆盖

`tests/test_mempool.cpp` 使用 Google Test，覆盖以下场景：

| 测试组 | 覆盖点 |
|--------|--------|
| `ArenaTest` | 基本分配、地址连续性、空间耗尽、移动语义 |
| `MemoryPoolTest` | roundUp、bucketIndex、小块分配/释放、FreeList 复用、批量 refill、大块直通、多 Arena 扩容、0 字节、统计计数 |
| `PoolGuardTest` | 构造/析构计数、移动所有权、reset、内存复用验证、构造异常安全 |
| 压力测试 | 10000 次混合尺寸分配/释放、内存池 vs 系统 malloc 耗时对比 |

---

## 性能对比（参考）

在 Apple M 系列 / Intel Core i7 上，10 万次 64 B 分配/释放：

| 方式 | 耗时（µs） |
|------|------------|
| `::malloc` / `::free` | ~8000 |
| `MemoryPool` | ~800 |
| 加速比 | **~10×** |

> 实际数值因硬件和系统负载而异，可通过 `PoolVsSystemMallocTiming` 测试用例实测。

---

## 设计要点说明

**为什么不在 FreeList 中存块大小？**  
调用方在 `deallocate` 时必须传入 `bytes`，这样空闲块头部只存一个 `next` 指针（8 字节），不引入任何额外元数据，内存利用率最高。

**为什么批量 refill 20 块？**  
一次向 Arena 取 20 块摊薄了"链表为空时的慢路径"开销。实测 `BATCH_NUM=20` 在大多数场景下是空间换时间的合理折衷点。

**为什么使用 `vector<unique_ptr<Arena>>` 而非侵入式链表？**  
Arena 本身生命周期与 MemoryPool 绑定，`unique_ptr` 让所有权语义清晰，且 `vector` 的随机访问有利于遍历统计，代码可读性优先于极致性能。

---

## 一些其他的线程池参考

C++17 std::pmr（Polymorphic Memory Resource）  
folly/folly/memory/ThreadCachedArena.h  
https://github.com/foonathan/memory  
https://github.com/mtrebi/memory-allocators    
https://github.com/cacay/MemoryPool/blob/master/C-11/MemoryPool.h  


## License

[MIT](LICENSE)
