// Singleton resources and double-buffered events.
#pragma once

#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "bytes.hpp"
#include "core.hpp"

namespace wh {

template <class T>
std::string resource_name() {
    if constexpr (requires { T::name(); }) {
        return T::name();
    } else {
        return T::kName;
    }
}

// A resource takes part in snapshots when it is plain data or brings its own
// save/load. Anything else is transient (rebuilt every frame, like a grid).
template <class T>
concept CustomSaved = requires(const T& c, T& m, ByteWriter& w, ByteReader& r) {
    c.save(w);
    m.load(r);
};

class ResourceBase {
public:
    virtual ~ResourceBase() = default;
    virtual bool snapshotted() const = 0;
    virtual void save(ByteWriter& w) const = 0;
    virtual void load(ByteReader& r) = 0;
    virtual void frame_end() {}
    std::string name;
};

template <class T>
class ResourceSlot final : public ResourceBase {
public:
    explicit ResourceSlot(T v) : value(std::move(v)) {
        // Plain-data resources are saved as raw bytes, so they must not have padding.
        if constexpr (!CustomSaved<T> && std::is_trivially_copyable_v<T>) assert_padding_free<T>();
        name = resource_name<T>();
    }
    bool snapshotted() const override { return CustomSaved<T> || std::is_trivially_copyable_v<T>; }
    void save(ByteWriter& w) const override {
        if constexpr (CustomSaved<T>) {
            value.save(w);
        } else if constexpr (std::is_trivially_copyable_v<T>) {
            w.bytes(&value, sizeof(T));
        }
    }
    void load(ByteReader& r) override {
        if constexpr (CustomSaved<T>) {
            value.load(r);
        } else if constexpr (std::is_trivially_copyable_v<T>) {
            r.bytes(&value, sizeof(T));
        }
    }
    void frame_end() override {
        if constexpr (requires { value.update(); }) value.update();
    }
    T value;
};

// Events sent during frame N are readable during frame N+1, then dropped.
// World::end_frame() swaps the buffers. A system that sends events must
// declare a write of Events<T>; readers declare a read, so the scheduler
// never lets a sender and a reader of the same frame race.
template <Component T>
class Events {
    static_assert(padding_free_v<T>, "event type has padding bytes; saves copy events verbatim");

public:
    static std::string name() { return std::string("Events<") + T::kName + ">"; }

    void send(const T& e) { back_.push_back(e); }
    std::span<const T> read() const { return front_; }
    std::size_t pending() const { return back_.size(); }
    void update() {
        front_.swap(back_);
        back_.clear();
    }
    void save(ByteWriter& w) const {
        for (const auto* buf : {&front_, &back_}) {
            w.u32(std::uint32_t(buf->size()));
            w.bytes(buf->data(), buf->size() * sizeof(T));
        }
    }
    void load(ByteReader& r) {
        for (auto* buf : {&front_, &back_}) {
            buf->resize(r.count(sizeof(T)));
            r.bytes(buf->data(), buf->size() * sizeof(T));
        }
    }

private:
    std::vector<T> front_, back_;
};

}  // namespace wh
