#pragma once

#include <type_traits>
#include <utility>

#include "spes/core/assert.h"
#include "spes/core/memory.h"

namespace spes::render {

// A small type-erased callable backed by an Allocator. Unlike std::function it allocates nothing
// on the heap: the callable lives in the renderer's per-frame arena and is destroyed explicitly
// when the pass record is cleared (before the arena is reset). Moves transfer ownership, so pass
// records can live in a pmr vector that grows while passes are added.
//
// The callable must be copy- or move-constructible into the arena. Captured objects with
// non-trivial destructors are supported: their destructor runs in reset().
template <typename Signature> class ArenaFunction;

template <typename R, typename... Args> class ArenaFunction<R(Args...)> {
public:
    ArenaFunction() = default;

    template <typename Function,
              typename = std::enable_if_t<!std::is_same_v<std::decay_t<Function>, ArenaFunction>>>
    ArenaFunction(Allocator& allocator, Function&& function) {
        using Stored = std::decay_t<Function>;
        Stored* stored = create<Stored>(allocator, std::forward<Function>(function));
        SPES_ASSERT(stored != nullptr, "arena function allocation failed");
        m_callable = stored;
        m_allocator = &allocator;
        m_invoke = &invoke<Stored>;
        m_destroy = &destroyCallable<Stored>;
    }

    ~ArenaFunction() { reset(); }

    ArenaFunction(const ArenaFunction&) = delete;
    ArenaFunction& operator=(const ArenaFunction&) = delete;

    ArenaFunction(ArenaFunction&& other) noexcept { takeFrom(other); }

    ArenaFunction& operator=(ArenaFunction&& other) noexcept {
        if (this != &other) {
            reset();
            takeFrom(other);
        }
        return *this;
    }

    R operator()(Args... args) const {
        SPES_ASSERT(m_invoke != nullptr, "called an empty arena function");
        return m_invoke(m_callable, std::forward<Args>(args)...);
    }

    bool empty() const { return m_invoke == nullptr; }

    void reset() noexcept {
        if (m_destroy != nullptr) {
            m_destroy(*m_allocator, m_callable);
        }
        m_callable = nullptr;
        m_allocator = nullptr;
        m_invoke = nullptr;
        m_destroy = nullptr;
    }

private:
    template <typename Stored> static R invoke(void* callable, Args... args) {
        return (*static_cast<Stored*>(callable))(std::forward<Args>(args)...);
    }

    template <typename Stored> static void destroyCallable(Allocator& allocator, void* callable) {
        destroy<Stored>(allocator, static_cast<Stored*>(callable));
    }

    void takeFrom(ArenaFunction& other) noexcept {
        m_callable = other.m_callable;
        m_allocator = other.m_allocator;
        m_invoke = other.m_invoke;
        m_destroy = other.m_destroy;
        other.m_callable = nullptr;
        other.m_allocator = nullptr;
        other.m_invoke = nullptr;
        other.m_destroy = nullptr;
    }

    using Invoke = R (*)(void*, Args...);
    using Destroy = void (*)(Allocator&, void*);

    void* m_callable = nullptr;
    Allocator* m_allocator = nullptr;
    Invoke m_invoke = nullptr;
    Destroy m_destroy = nullptr;
};

}  // namespace spes::render
