/**
 * @file Signal.h
 * @brief Minimal thread-safe, typed signal/slot primitive (replacement for Poco::BasicEvent).
 * @details
 * Provides Connection, the RAII handle of one subscription, and Signal<E>, a list of handlers for events of
 * type E. EventBus (Events.h) holds one Signal per event type.
 *
 * Guarantees:
 * - connect() and disconnect() may be called at any time, from any thread, even from inside a handler. The
 *   slot list is copy-on-write, and no lock is held while a handler runs.
 * - Connection::disconnect() (and the Connection destructor) wait until handlers of that slot that are
 *   running on other threads have returned. An observer can therefore be destroyed right after disconnecting.
 *   A handler that disconnects itself does not wait for itself.
 * - Handlers can run concurrently on different threads, and must be thread-safe. Exceptions escaping a handler
 *   are swallowed.
 * - A Connection stays valid, and becomes a no-op, if the Signal is destroyed before it.
 *
 * Synchronisation of emit() and disconnect(), as a state flow for one slot:
 * @dot
 * digraph SignalSync {
 *   node [shape=box, style=rounded, fontname="Helvetica"];
 *   Snap   [label="emit(): copy the list pointer under the state mutex"];
 *   Alive  [shape=diamond, label="slot.alive ?"];
 *   Inc    [label="inflight++ (under slot mutex)"];
 *   Call   [label="call handler, no lock held"];
 *   Dec    [label="inflight--, notify if zero"];
 *   Skip   [label="skip slot"];
 *   Remove [label="disconnect(): removeSlot, copy-on-write"];
 *   Clear  [label="alive = false (under slot mutex)"];
 *   Wait   [label="wait until inflight <= self"];
 *   Snap  -> Alive;
 *   Alive -> Inc   [label="yes"];
 *   Alive -> Skip  [label="no"];
 *   Inc   -> Call;
 *   Call  -> Dec;
 *   Remove -> Clear [label="then"];
 *   Clear -> Wait;
 * }
 * @enddot
 *
 * Once alive is cleared, no new invocation of that slot can start. Invocations already in flight are
 * waited for, except those running on the calling thread (self-disconnect).
 */
#pragma once

#include "Export.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

/**
 * @brief Namespace of the ThreadPool module (see the module overview in ThreadPool.h).
 */
namespace TK4CPP::TP {

/**
 * @brief RAII handle of a signal subscription.
 * @details
 * Move-only. The subscription is removed when the handle is destroyed or when disconnect() is called. Use
 * release() to keep the subscription alive for the lifetime of the signal.
 *
 * The handle holds a std::function that captures a weak reference to the signal's state and the shared slot.
 * Destroying the handle after the signal has been destroyed is therefore harmless.
 *
 * @par Thread-safety
 * A single Connection object is not safe to use from two threads at once. Different connections may be used
 * from different threads.
 * @sa Signal::connect(), EventBus::on()
 */
class [[nodiscard]] Connection {
public:
    /**
     * @brief Creates an empty handle that owns no subscription.
     * @post connected() == false.
     */
    Connection() noexcept = default;
    /**
     * @brief Transfers the subscription from @p o to this handle.
     * @param o The source. Left empty.
     * @post o.connected() == false.
     */
    Connection(Connection&& o) noexcept : _disconnect(std::exchange(o._disconnect, nullptr)) {}
    /**
     * @brief Disconnects this handle's current subscription, then takes over the one from @p o.
     * @param o The source. Left empty. Self-assignment does nothing.
     * @post o.connected() == false.
     * @note Disconnecting the old subscription can wait for handlers running on other threads, as in disconnect().
     */
    Connection& operator=(Connection&& o) noexcept {
        if (this != &o) {
            disconnect();
            _disconnect = std::exchange(o._disconnect, nullptr);
        }
        return *this;
    }
    /**
     * @brief Copying is forbidden: a subscription has exactly one owner.
     */
    Connection(const Connection&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    Connection& operator=(const Connection&) = delete;
    /**
     * @brief Disconnects the subscription, waiting for handlers in flight on other threads.
     */
    ~Connection() { disconnect(); }

    /**
     * @brief Removes the subscription. Idempotent.
     * @details Removes the slot from the signal, then waits for the handler invocations of that slot which run on
     *          other threads to return. See Signal for the full algorithm.
     * @post connected() == false.
     * @warning Two handlers that disconnect each other's connections from different threads can deadlock. Each
     *          waits for the other's handler to return, and that handler is itself waiting in disconnect().
     * @warning The removal allocates a new slot list. The function is noexcept, so an allocation failure
     *          during the removal calls std::terminate.
     */
    void disconnect() noexcept {
        if (auto fn = std::exchange(_disconnect, nullptr)) fn();
    }

    /**
     * @brief Detaches the handle, so the subscription lives as long as the signal.
     * @post connected() == false. The handler stays subscribed and can no longer be disconnected through this object.
     */
    void release() noexcept { _disconnect = nullptr; }

    /**
     * @brief Tells whether the handle owns a subscription.
     * @return true while the handle owns a subscription that has not been disconnected or released.
     */
    [[nodiscard]] bool connected() const noexcept { return static_cast<bool>(_disconnect); }

private:
    /// Signal creates connections through the private constructor.
    template<class E> friend class Signal;
    /**
     * @brief Creates a handle that will run @p fn to disconnect.
     * @param fn The disconnect action, captured by Signal::connect().
     */
    explicit Connection(std::function<void()> fn) : _disconnect(std::move(fn)) {}
    /// The disconnect action. Empty when the handle owns nothing.
    std::function<void()> _disconnect;
};

/**
 * @brief Implementation details of the signal primitive. Not part of the public API.
 */
namespace detail {

/**
 * @brief Returns the list of slots whose handlers the calling thread is currently running.
 * @details Used by waitForInflight() to recognise a self-disconnect: the thread's own invocations are not waited for.
 *          The list is a thread-local vector, so each thread sees only its own invocations.
 *          Defined in the library (not inline), so that every shared object uses the same thread-local.
 * @return Reference to the calling thread's list. Valid only on that thread.
 */
TK4CPP_TP_API std::vector<const void*>& activeSlotsOnThisThread();

} // namespace detail

/**
 * @brief Signal carrying events of type @p E.
 * @details
 * Handlers are stored as a copy-on-write list of slots. The list is replaced, never modified in place, so an
 * emitter that holds an older list keeps iterating over a stable snapshot.
 *
 * @tparam E Event payload, passed to handlers as `const E&`.
 *
 * @par Algorithm (connect)
 * 1. Create a new Slot that holds the handler.
 * 2. Under the state mutex: copy the current list, append the slot, store the new size, and publish the copy.
 * 3. Return a Connection that captures a weak pointer to the state and a shared pointer to the slot.
 *
 * @par Algorithm (emit)
 * 1. Under the state mutex, copy the shared pointer to the current list. Release the mutex.
 * 2. For each slot of the snapshot, in registration order:
 *    a. Under the slot mutex: if the slot is not alive, skip it. Otherwise increment inflight.
 *    b. Push the slot on the thread-local active list.
 *    c. Call the handler inside try/catch(...). Exceptions are discarded.
 *    d. Pop the active list. Under the slot mutex, decrement inflight, and notify the slot's condition variable if it reaches zero.
 *
 * @par Algorithm (disconnect)
 * 1. removeSlot(): under the state mutex, copy the list without this slot, store the size, and publish.
 *    This is skipped if the signal no longer exists.
 * 2. waitForInflight(): under the slot mutex, set alive = false. Count how many times this slot is on the
 *    calling thread's active list (self, the depth of self-disconnect). Wait on the condition variable until
 *    inflight <= self.
 *
 * @par Complexity
 * Let \f$ n \f$ be the number of subscribers.
 * - connect() and disconnect(): \f$ O(n) \f$ to copy the list, plus the wait in disconnect().
 * - emit(): \f$ O(n) \f$ slot visits, each under one slot mutex, plus one state-mutex acquisition.
 * - hasListeners(): \f$ O(1) \f$, a single atomic load.
 *
 * @invariant count equals the size of the published list.
 * @invariant A slot whose alive flag is false is never called again.
 *
 * @sa EventBus, Connection
 */
template<class E>
class Signal {
public:
    /**
     * @brief Type of a registered handler.
     */
    using Handler = std::function<void(const E&)>;

    /**
     * @brief Creates a signal with no handlers.
     * @post hasListeners() == false.
     */
    Signal() : _state(std::make_shared<State>()) {}
    /**
     * @brief Copying is forbidden: connections refer to the signal's state.
     */
    Signal(const Signal&) = delete;
    /**
     * @brief Copy assignment is forbidden, for the same reason.
     */
    Signal& operator=(const Signal&) = delete;

    /**
     * @brief Registers a handler.
     * @details Runs the connect algorithm described in the class documentation. The handler is called for every
     *          later emit() of this signal, until the connection is disconnected.
     * @param handler Callable invocable as `void(const E&)`. Moved into the slot.
     * @return Connection that removes the handler when destroyed.
     * @note Handlers run in registration order within one emit(). Handlers registered during an emit() are
     *       not called by that emit(), because the emitter iterates over the snapshot it took.
     * @throws std::bad_alloc if the slot or the new list cannot be allocated.
     */
    [[nodiscard]] Connection connect(Handler handler) {
        auto slot = std::make_shared<Slot>();
        slot->fn = std::move(handler);
        {
            std::lock_guard lk(_state->mutex);
            auto next = std::make_shared<SlotList>(*_state->slots);
            next->push_back(slot);
            _state->count.store(next->size(), std::memory_order_release);
            _state->slots = std::move(next);
        }
        return Connection([weakState = std::weak_ptr<State>(_state), slot]() {
            if (auto st = weakState.lock()) removeSlot(*st, slot);
            waitForInflight(*slot);
        });
    }

    /**
     * @brief Tells whether at least one handler is registered.
     * @return true if the published list is not empty. Cheap and lock-free (an atomic load of the size).
     */
    [[nodiscard]] bool hasListeners() const noexcept {
        return _state->count.load(std::memory_order_acquire) != 0;
    }

    /**
     * @brief Invokes every registered handler with @p event, in registration order.
     * @details Runs the emit algorithm described in the class documentation. Handler exceptions are discarded.
     * @param event Event passed to each handler by const reference. Its lifetime covers the call.
     * @note noexcept: a failure to acquire a mutex inside emit() terminates the program. The handlers themselves
     *       cannot break the emit, because their exceptions are caught.
     */
    void emit(const E& event) const noexcept {
        std::shared_ptr<const SlotList> snapshot;
        {
            std::lock_guard lk(_state->mutex);
            snapshot = _state->slots;
        }
        for (const auto& slot : *snapshot) {
            {
                std::lock_guard lk(slot->mutex);
                if (!slot->alive) continue;
                ++slot->inflight;
            }
            auto& active = detail::activeSlotsOnThisThread();
            active.push_back(slot.get());
            try { slot->fn(event); } catch (...) { /* handlers must not break the pool */ }
            active.pop_back();
            {
                std::lock_guard lk(slot->mutex);
                if (--slot->inflight == 0) slot->cv.notify_all();
            }
        }
    }

private:
    /**
     * @brief One registered handler, with the bookkeeping that disconnect needs.
     * @details Shared between the published list, the Connection and the running emitters. The slot is destroyed
     *          when the last of them releases it.
     */
    struct Slot {
        /// Protects the slot's inflight counter and alive flag, and pairs with cv.
        std::mutex              mutex;
        /// Notified when inflight drops to zero, so that a disconnect waiting for in-flight calls can proceed.
        std::condition_variable cv;
        /// Number of invocations of this slot's handler currently running on any thread.
        std::size_t             inflight = 0;
        /// False once a disconnect has started. A false value stops new invocations.
        bool                    alive    = true;
        /// The handler. Never reassigned after the slot is published.
        Handler                 fn;
    };
    /**
     * @brief The list of slots, in registration order. Replaced as a whole on every change.
     */
    using SlotList = std::vector<std::shared_ptr<Slot>>;
    /**
     * @brief State shared by the signal and its connections: the published list and its size.
     * @details Connections hold a weak pointer to it, so they can tell whether the signal still exists.
     */
    struct State {
        /// Serialises publication of a new list, and the copy of the pointer taken by emitters.
        std::mutex                         mutex;
        /// The published list. Immutable once published. Replaced under mutex by connect() and removeSlot().
        std::shared_ptr<const SlotList>    slots = std::make_shared<const SlotList>();
        /// Size of the published list. Read without the mutex by hasListeners().
        std::atomic<std::size_t>           count{ 0 };
    };

    /**
     * @brief Publishes a copy of the list without @p slot.
     * @details Under the state mutex, the list is copied with std::remove removing the slot, the count is stored,
     *          and the copy is published. Emitters that hold the old list still see the slot until they finish.
     * @param st The signal's state.
     * @param slot The slot to remove. Removing a slot that is not present is a no-op apart from the copy.
     * @par Complexity
     * \f$ O(n) \f$.
     */
    static void removeSlot(State& st, const std::shared_ptr<Slot>& slot) {
        std::lock_guard lk(st.mutex);
        auto next = std::make_shared<SlotList>(*st.slots);
        next->erase(std::remove(next->begin(), next->end(), slot), next->end());
        st.count.store(next->size(), std::memory_order_release);
        st.slots = std::move(next);
    }

    /**
     * @brief Stops new invocations of @p slot and waits for the running ones on other threads.
     * @details Under the slot mutex, the alive flag is cleared, so no emitter can start a new call. The number of
     *          calls on the current thread (self) is counted in the active list. The wait ends when inflight is at most
     *          that number, so self-disconnect does not deadlock.
     * @param slot The slot being disconnected.
     * @par Complexity Proportional to the depth of the active list (for self) plus the time of the in-flight calls.
     */
    static void waitForInflight(Slot& slot) {
        const auto& active = detail::activeSlotsOnThisThread();
        const std::size_t self = static_cast<std::size_t>(std::count(active.begin(), active.end(),
                                                                      static_cast<const void*>(&slot)));
        std::unique_lock lk(slot.mutex);
        slot.alive = false;
        slot.cv.wait(lk, [&] { return slot.inflight <= self; });
    }

    /// The shared state of the signal, which connections also reference weakly.
    std::shared_ptr<State> _state;
};

} // namespace TK4CPP::TP
