#pragma once

/**
 * @file Properties.hpp
 * @brief Single-property and property-bag abstractions for the TK4CPP framework.
 * @details Declares the visitor-based serialization interfaces (Serializable, Serializer), the exception type
 *          PropertyError, a single named Property, and the keyed, insertion-ordered bag Properties. Everything
 *          except the forward declarations is in the header, so no library export macro is needed.
 *
 * Depends on Value.hpp (TK4CPP::Utility::Value, TK4CPP::Utility::ValueFactory,
 * TK4CPP::Utility::VariantMember, TK4CPP::Utility::VariableValue).
 *
 * Layout (all inside namespace TK4CPP::Utility):
 *   Serializable          — abstract mixin: any object that accepts a Serializer
 *   Serializer            — abstract visitor base for serialization strategies
 *   Property              — key/value pair (key fixed at creation; the Value it holds is mutable)
 *   PropertyError         — domain exception thrown by Properties operations
 *   Properties            — ordered, keyed bag of Property objects
 */

#include "TK4CPP/Utility/Value.hpp"

#include <list>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <iterator>
#include <ranges>


namespace TK4CPP::Utility {

// ================================================================
//  Forward declarations
// ================================================================

class Property;
class Properties;
class Serializer;


// ================================================================
//  Serializable — abstract mixin
//
//  Any class that can be visited by a Serializer inherits from this.
//  The accept() method implements the double-dispatch (Visitor pattern).
// ================================================================

/**
 * @brief Abstract base for objects that a Serializer can visit.
 * @details Implements the element side of the Visitor pattern: a concrete serializer calls accept(), which hands
 *          the object back to the visitor through the matching visit() overload.
 * @note No copy or move operations are declared here; the derived classes decide them.
 */
class Serializable {
public:
    /**
     * @brief Virtual destructor, so that objects can be deleted through a Serializable pointer.
     */
    virtual ~Serializable() = default;

    /**
     * @brief Accept a serializer visitor. Implementations call visitor->visit(this).
     * @param visitor The visitor; must not be null.
     */
    virtual void accept(Serializer* visitor) = 0;
};


// ================================================================
//  Serializer — abstract visitor base
//
//  Concrete serializers (JSON, XML, binary, …) derive from this and
//  override the visit() overloads they care about.
// ================================================================

/**
 * @brief Abstract visitor base for serialization strategies.
 * @details A concrete serializer (JSON, XML, binary, …) overrides both visit() overloads. The pointers passed in
 *          are non-owning and valid only for the duration of the call.
 */
class Serializer {
public:
    /**
     * @brief Virtual destructor.
     */
    virtual ~Serializer() = default;

    /**
     * @brief Visit a single Property.
     * @param property Non-owning pointer to the Property; must not be null.
     */
    virtual void visit(Property*   property)   = 0;

    /**
     * @brief Visit a Properties bag.
     * @param properties Non-owning pointer to the bag; must not be null.
     */
    virtual void visit(Properties* properties) = 0;
};


// ================================================================
//  PropertyError — domain exception
// ================================================================

/**
 * @brief Exception thrown by Property and Properties for invalid keys, null values and missing keys.
 * @details Derives from std::runtime_error and inherits its constructors. The message is a formatted text.
 */
struct PropertyError : std::runtime_error {
    /// Inherits the std::runtime_error constructors.
    using std::runtime_error::runtime_error;
};


// ================================================================
//  Property — key / value pair
//
//  A Property is always created through one of the static create()
//  factory overloads; the constructor is private to enforce this.
//  The value is stored as a shared_ptr<Value> so that Properties
//  can share values without copying when get() is called.
// ================================================================

/**
 * @brief A named value. The key is fixed when the Property is created; the Value it holds can be changed through value().
 * @details Instances are always managed by std::shared_ptr<Property>, created through create(). The value is a
 *          shared_ptr<Value>, so the same Value can be held by several owners.
 * @note Not thread-safe. Concurrent reads are safe; any write to the Value needs external synchronization.
 * @warning value_ref() returns a reference into the Value this Property owns. The reference is valid only while
 *          this Property (or another owner of the same Value) keeps that Value alive.
 */
class Property final : public Serializable {
public:
    // ---- Factory ----------------------------------------------------

    /**
     * @brief Create a Property that shares an existing Value.
     * @param key   Key of the property; must not be empty (moved).
     * @param value Shared Value; must not be null (moved, so the Property keeps a reference to it).
     * @return A new shared Property.
     * @throws PropertyError if key is empty or value is null.
     * @throws std::bad_alloc if the Property cannot be allocated.
     */
    [[nodiscard]]
    static std::shared_ptr<Property> create(std::string            key,
                                            std::shared_ptr<Value> value)
    {
        if (key.empty())
            throw PropertyError("Property::create() — key must not be empty");
        if (!value)
            throw PropertyError("Property::create() — value must not be null");
        return std::shared_ptr<Property>(new Property(std::move(key), std::move(value)));
    }

    /**
     * @brief Create a Property from any type that Value can be constructed from.
     * @tparam T Any type satisfying std::constructible_from<Value, T>.
     * @param key Key of the property; must not be empty (moved).
     * @param val Value source; forwarded into a new Value.
     * @return A new shared Property that owns a new Value.
     * @throws PropertyError if key is empty.
     * @throws std::bad_alloc if the Value or Property cannot be allocated.
     */
    template<typename T>
        requires std::constructible_from<Value, T>
    [[nodiscard]]
    static std::shared_ptr<Property> create(std::string key, T&& val)
    {
        return create(std::move(key),
                      std::make_shared<Value>(std::forward<T>(val)));
    }

    // ---- Accessors --------------------------------------------------

    /**
     * @brief The property key.
     * @return A const reference to the key. It is never empty and does not change for the life of the object.
     */
    [[nodiscard]] const std::string& key() const noexcept { return key_; }

    /**
     * @brief The property value.
     * @return A shared pointer to the Value; never null. The returned handle keeps that Value alive after this Property is destroyed.
     */
    [[nodiscard]] std::shared_ptr<Value>       value()       noexcept { return value_; }

    /**
     * @brief The property value, read-only.
     * @return A shared pointer to the const Value; never null.
     */
    [[nodiscard]] std::shared_ptr<const Value> value() const noexcept { return value_; }

    /**
     * @brief Typed access to the inner variant value.
     * @tparam T A type satisfying VariantMember.
     * @return The held value if its type is T, otherwise std::nullopt.
     */
    template<VariantMember T>
    [[nodiscard]] std::optional<T> value_as() const noexcept {
        return value_->get<T>();
    }

    /**
     * @brief Typed access to the inner variant value, throwing on a type mismatch.
     * @tparam T A type satisfying VariantMember.
     * @return A reference to the held value.
     * @throws TypeError if the held type is not T.
     * @warning The reference is valid only while the Value is alive. Calling set() on the owning Properties, or
     *          remove() on it, can release the Value.
     */
    template<VariantMember T>
    [[nodiscard]] const T& value_ref() const {
        return value_->as<T>();
    }

    // ---- Serializable -----------------------------------------------

    /**
     * @brief Visit this Property with @p visitor.
     * @param visitor Visitor; must not be null.
     */
    void accept(Serializer* visitor) override {
        visitor->visit(this);
    }

    // ---- Representation ---------------------------------------------

    /**
     * @brief Diagnostic text of the form Property{key='...', value=...}.
     * @return The text.
     */
    [[nodiscard]] std::string to_string() const {
        return std::format("Property{{key='{}', value={}}}", key_, value_->to_string());
    }

    /**
     * @brief Stream insertion for Property; writes to_string().
     * @param os Output stream.
     * @param p  Property to write.
     * @return @p os.
     */
    friend std::ostream& operator<<(std::ostream& os, const Property& p) {
        return os << p.to_string();
    }

private:
    /**
     * @brief Private constructor; use create().
     * @param key   Key (moved).
     * @param value Shared Value (moved).
     */
    // Private constructor — use create()
    Property(std::string key, std::shared_ptr<Value> value)
        : key_(std::move(key))
        , value_(std::move(value))
    {}

    /// Key, fixed at construction; never empty.
    std::string            key_;
    /// The owned Value; never null.
    std::shared_ptr<Value> value_;
};


// ================================================================
//  Properties — ordered, keyed bag of Property objects
//
//  Internally stores properties in both:
//    • an unordered_map  for O(1) keyed lookup
//    • an ordered list   to preserve insertion order (used by get_all,
//      iterators, and the Serializer visitor)
//
//  All mutating operations keep the two structures in sync.
// ================================================================

/**
 * @brief Keyed bag of Property objects that keeps insertion order.
 * @details Two containers hold the same entries. A std::list of shared Property pointers, in insertion order,
 *          is the source of truth for order and iteration. An unordered_map from key to list iterator gives O(1)
 *          lookup and O(1) removal. Replacing the value of an existing key keeps its position.
 *
 * @dot
 * digraph Properties {
 *   rankdir=LR;
 *   node [shape=box, fontname="Helvetica"];
 *   index  [label="index_\n(unordered_map key -> list iterator)"];
 *   order  [label="order_\n(std::list<shared_ptr<Property>>, insertion order)"];
 *   p1     [label="Property \"a\""];
 *   p2     [label="Property \"b\""];
 *   index -> order [label="iterator into"];
 *   order -> p1;
 *   order -> p2;
 * }
 * @enddot
 *
 * @note Not thread-safe. Concurrent reads are safe; any write needs external synchronization.
 * @warning The copy operations are defaulted, and index_ holds iterators into order_. A copy's index_ therefore
 *          keeps pointing into the source's list. Using a copy after the source is destroyed or changed is undefined
 *          behaviour (confirmed as heap-use-after-free under AddressSanitizer). Use move, or rebuild the copy
 *          through merge(), until copy operations are fixed.
 * @warning The non-const begin() and end() return list iterators. Assigning through one of them (for example
 *          `*it = Property::create(...)`) can desynchronise index_ from order_.
 */
class Properties final : public Serializable {
public:
    // ---- Types ------------------------------------------------------

    /// Shared pointer to a Property, as stored in the list.
    using PropertyPtr  = std::shared_ptr<Property>;
    /// Insertion-ordered list of shared Property pointers.
    using PropertyList = std::list<PropertyPtr>;
    /// Mutable iterator over the insertion-ordered list. See the warning on begin().
    using iterator       = PropertyList::iterator;
    /// Const iterator over the insertion-ordered list.
    using const_iterator = PropertyList::const_iterator;

    // ---- Constructors / assignment ----------------------------------

    /**
     * @brief Construct an empty bag.
     */
    Properties() = default;

    /**
     * @brief Construct from an initializer list of {key, value} pairs.
     * @details The pairs are inserted in order through set(). A repeated key keeps its first position and takes the
     *          last value.
     * @param init Pairs of key and Value; keys must not be empty.
     * @throws PropertyError if a key is empty.
     */
    Properties(std::initializer_list<std::pair<std::string, Value>> init) {
        for (auto& [k, v] : init)
            set(k, v);
    }

    /**
     * @brief Copy constructor (defaulted).
     * @warning See the class-level warning: the copy's index_ still points into the source's order_.
     * @param other Source bag.
     */
    Properties(const Properties&)            = default;

    /**
     * @brief Move constructor (defaulted). The list nodes move with the list, so the iterators in index_ stay valid.
     * @param other Source bag, left empty.
     */
    Properties(Properties&&)                 = default;

    /**
     * @brief Copy assignment (defaulted).
     * @warning See the class-level warning on copy operations.
     * @param other Source bag.
     * @return *this.
     */
    Properties& operator=(const Properties&) = default;

    /**
     * @brief Move assignment (defaulted).
     * @param other Source bag, left empty or in a valid state.
     * @return *this.
     */
    Properties& operator=(Properties&&)      = default;

    /**
     * @brief Destructor (defaulted).
     */
    ~Properties()                            = default;

    // ---- Mutators ---------------------------------------------------

    /**
     * @brief Insert or replace a property by key.
     *
     * If a property with the same key already exists, the list node is given a new Property that has the same key and
     * the new value. The node keeps its position, so the iterator in index_ stays valid. Handles returned earlier by
     * get_property() still refer to the old Property, so they keep the old value. A new key is appended at the end.
     *
     * @par Algorithm
     *      1. Reject an empty key or a null value.
     *      2. Look the key up in index_.
     *      3a. If it exists, replace the Property in its list node with a new one.
     *      3b. Otherwise create a Property, append it to order_, and record its iterator in index_.
     * @par Complexity
     *      O(1) on average for the lookup and append. Iterators to other elements stay valid.
     *
     * @param key   Must not be empty.
     * @param value Pre-built shared_ptr<Value>; must not be null.
     * @throws PropertyError if key is empty or value is null.
     * @throws std::bad_alloc if memory is exhausted. No strong guarantee: if allocating the index entry fails after a
     *         new key has been appended to order_, the bag is left with an entry that has no index record.
     */
    void set(const std::string& key, std::shared_ptr<Value> value) {
        if (key.empty())
            throw PropertyError("Properties::set() — key must not be empty");
        if (!value)
            throw PropertyError("Properties::set() — value must not be null");

        auto it = index_.find(key);
        if (it != index_.end()) {
            // Key exists: replace the shared_ptr stored in the list node.
            // The list iterator (it->second) remains valid; only the
            // pointed-to shared_ptr is overwritten.
            *(it->second) = Property::create(key, std::move(value));
        } else {
            auto prop = Property::create(key, std::move(value));
            order_.push_back(prop);
            index_.emplace(key, std::prev(order_.end()));
        }
    }

    /**
     * @brief Insert or replace, building the Value from any compatible type.
     * @tparam T Any type satisfying std::constructible_from<Value, T>.
     * @param key Must not be empty.
     * @param val Source for the new Value.
     * @throws PropertyError if key is empty.
     */
    /// Insert or replace — builds Value from any compatible type.
    template<typename T>
        requires std::constructible_from<Value, T>
    void set(const std::string& key, T&& val) {
        set(key, std::make_shared<Value>(std::forward<T>(val)));
    }

    /**
     * @brief Insert or replace from an existing Value, which is copied.
     * @param key Must not be empty.
     * @param val Value to copy.
     * @throws PropertyError if key is empty.
     */
    /// Insert or replace from an existing Value (copied).
    void set(const std::string& key, const Value& val) {
        set(key, std::make_shared<Value>(val));
    }

    /**
     * @brief Remove a property by key.
     * @details Erases the list node and the index entry. Iterators to the removed element are invalidated; all
     *          others stay valid.
     * @param key Key to remove.
     * @return true if the key existed and was removed, false otherwise.
     */
    bool remove(const std::string& key) noexcept {
        auto it = index_.find(key);
        if (it == index_.end()) return false;
        order_.erase(it->second);
        index_.erase(it);
        return true;
    }

    /**
     * @brief Remove all properties.
     * @details Invalidates every iterator into this bag.
     */
    void clear() noexcept {
        order_.clear();
        index_.clear();
    }

    // ---- Queries ----------------------------------------------------

    /**
     * @brief True if the bag holds no properties.
     * @return The result of the test.
     */
    [[nodiscard]] bool        empty()    const noexcept { return order_.empty(); }

    /**
     * @brief Number of properties.
     * @return The number of entries; equal to the number of distinct keys.
     */
    [[nodiscard]] std::size_t size()     const noexcept { return order_.size();  }

    /**
     * @brief True if the key is present.
     * @param key Key to look up.
     * @return true if an entry with this key exists.
     */
    [[nodiscard]] bool        contains(const std::string& key) const noexcept {
        return index_.contains(key);
    }

    // ---- Accessors --------------------------------------------------

    /**
     * @brief Return the Value associated with key, or std::nullopt.
     *
     * Returns a shared_ptr, so the caller keeps the Value alive even after the property is replaced or removed. The
     * Value is not garbage-collected; it is released when its last owner goes away.
     *
     * @param key Key to look up.
     * @return The shared Value, or std::nullopt if the key is absent.
     */
    [[nodiscard]]
    std::optional<std::shared_ptr<Value>> get(const std::string& key) const noexcept {
        auto it = index_.find(key);
        if (it == index_.end()) return std::nullopt;
        return (*it->second)->value();
    }

    /**
     * @brief Return the typed inner value for key, or std::nullopt.
     *
     * Equivalent to get(key)->get<T>() but in a single call and
     * without throwing on missing key or wrong type.
     *
     * @tparam T A type satisfying VariantMember.
     * @param key Key to look up.
     * @return The held value if the key exists and holds a T, otherwise std::nullopt.
     */
    template<VariantMember T>
    [[nodiscard]] std::optional<T> get_as(const std::string& key) const noexcept {
        auto it = index_.find(key);
        if (it == index_.end()) return std::nullopt;
        return (*it->second)->value()->get<T>();
    }

    /**
     * @brief Return the typed inner value, throwing on missing key or
     *        wrong type.
     * @tparam T A type satisfying VariantMember.
     * @param key Key to look up.
     * @return A const reference to the held value.
     * @throws PropertyError if key does not exist.
     * @throws TypeError     if the held type does not match T.
     * @warning The reference is valid only while the Value stays alive. A later set() or remove() on this key can
     *          release it.
     */
    template<VariantMember T>
    [[nodiscard]] const T& require_as(const std::string& key) const {
        auto it = index_.find(key);
        if (it == index_.end())
            throw PropertyError(std::format(
                "Properties::require_as() — key '{}' not found", key));
        return (*it->second)->value()->as<T>();
    }

    /**
     * @brief Return the Property object for key, or nullptr.
     * @param key Key to look up.
     * @return A shared pointer to the Property, or nullptr if the key is absent. The handle keeps the Property alive.
     */
    [[nodiscard]]
    std::shared_ptr<Property> get_property(const std::string& key) const noexcept {
        auto it = index_.find(key);
        return (it != index_.end()) ? *it->second : nullptr;
    }

    /**
     * @brief Return all properties in insertion order.
     * @return A copy of the list of shared pointers. The Property objects are shared, not duplicated.
     * @note This is O(n) in the number of properties: it copies every list node.
     */
    [[nodiscard]] PropertyList get_all() const {
        return order_;          // cheap: list copy shares the shared_ptrs
    }

    /**
     * @brief Return all keys in insertion order.
     * @return A new vector of keys, in insertion order.
     */
    [[nodiscard]] std::vector<std::string> keys() const {
        std::vector<std::string> result;
        result.reserve(order_.size());
        for (const auto& prop : order_)
            result.push_back(prop->key());
        return result;
    }

    // ---- Merge / update ---------------------------------------------

    /**
     * @brief Merge another Properties bag into this one.
     *
     * @details Each entry of @p other is passed to set() in the order of @p other. Keys already present are replaced
     *          when @p overwrite is true and left unchanged when it is false. The Value objects are shared with
     *          @p other, not copied: both bags then hold the same Value for that key.
     *
     * @param other     Source bag.
     * @param overwrite If true (default), existing keys are replaced.
     *                  If false, existing keys are kept unchanged.
     * @throws PropertyError if an entry of @p other has an empty key.
     * @throws std::bad_alloc if memory is exhausted; the entries merged before the failure are kept.
     */
    void merge(const Properties& other, bool overwrite = true) {
        for (const auto& prop : other.order_) {
            if (overwrite || !contains(prop->key()))
                set(prop->key(), prop->value());
        }
    }

    // ---- Range / iterator support -----------------------------------

    /**
     * @brief Iterator to the first property, mutable.
     * @return Iterator to the first list element.
     * @warning Assigning through the returned iterator can desynchronise index_ from order_. Read through it only.
     */
    [[nodiscard]] iterator       begin()        noexcept { return order_.begin();  }

    /**
     * @brief Past-the-end iterator, mutable.
     * @return Past-the-end list iterator.
     * @warning See begin().
     */
    [[nodiscard]] iterator       end()          noexcept { return order_.end();    }

    /**
     * @brief Iterator to the first property, const.
     * @return Const iterator to the first list element.
     */
    [[nodiscard]] const_iterator begin()  const noexcept { return order_.begin();  }

    /**
     * @brief Past-the-end iterator, const.
     * @return Const past-the-end iterator.
     */
    [[nodiscard]] const_iterator end()    const noexcept { return order_.end();    }

    /**
     * @brief Iterator to the first property, const.
     * @return Const iterator to the first list element.
     */
    [[nodiscard]] const_iterator cbegin() const noexcept { return order_.cbegin(); }

    /**
     * @brief Past-the-end iterator, const.
     * @return Const past-the-end iterator.
     */
    [[nodiscard]] const_iterator cend()   const noexcept { return order_.cend();   }

    // ---- Serializable -----------------------------------------------

    /**
     * @brief Visit this bag with @p visitor.
     * @param visitor Visitor; must not be null.
     */
    void accept(Serializer* visitor) override {
        visitor->visit(this);
    }

    // ---- Representation ---------------------------------------------

    /**
     * @brief Multi-line diagnostic text listing every property in insertion order.
     * @return The text, starting with "Properties{" and ending with "}".
     */
    [[nodiscard]] std::string to_string() const {
        std::string result = "Properties{\n";
        for (const auto& prop : order_)
            result += std::format("  {}\n", prop->to_string());
        result += '}';
        return result;
    }

    /**
     * @brief Stream insertion for Properties; writes to_string().
     * @param os Output stream.
     * @param p  Bag to write.
     * @return @p os.
     */
    friend std::ostream& operator<<(std::ostream& os, const Properties& p) {
        return os << p.to_string();
    }

private:
    // Insertion-ordered list of properties (source of truth for order).
    /// Insertion-ordered entries; the source of truth for order and iteration.
    PropertyList order_;

    // Index: key → iterator into order_ (O(1) lookup, O(1) erase).
    /// Key-to-position index; each value is an iterator into order_.
    std::unordered_map<std::string, PropertyList::iterator> index_;
};

} // namespace TK4CPP::Utility
