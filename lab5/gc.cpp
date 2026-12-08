#include <algorithm>
#include <cassert>
#include <cstddef>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

struct Object {
    int id = 0;
    bool marked = false;
    bool old = false;
    unsigned age = 0;
    Object* forwarding = nullptr;

    const std::vector<Object*>& children() const { return edges; }

private:
    std::vector<Object*> edges;

    friend class MarkSweep;
    friend class CopyingGC;
    friend class GenerationalGC;
};

using Roots = std::vector<Object*>;
using OwnedObjects = std::vector<std::unique_ptr<Object>>;

void mark(const Roots& roots, bool old_only = false) {
    std::vector<Object*> pending;
    const auto enqueue = [&](Object* object) {
        if (object && !object->marked && (!old_only || object->old)) {
            object->marked = true;
            pending.push_back(object);
        }
    };

    for (auto* root : roots) {
        enqueue(root);
    }
    while (!pending.empty()) {
        auto* object = pending.back();
        pending.pop_back();
        for (auto* child : object->children()) {
            enqueue(child);
        }
    }
}

std::size_t sweep(OwnedObjects& heap) {
    const auto before = heap.size();
    heap.erase(std::remove_if(heap.begin(), heap.end(), [](const auto& object) {
        return !std::exchange(object->marked, false);
    }), heap.end());
    return before - heap.size();
}

class MarkSweep {
public:
    Roots roots;
    OwnedObjects heap;

    Object* allocate(int id) {
        auto& object = heap.emplace_back(std::make_unique<Object>());
        object->id = id;
        return object.get();
    }

    void add_child(Object* owner, Object* child) {
        owner->edges.push_back(child);
    }

    std::size_t collect() {
        mark(roots);
        return sweep(heap);
    }
};

class Space {
public:
    explicit Space(std::size_t capacity) : slots(capacity) {}

    bool full() const { return free == slots.size(); }
    std::size_t size() const { return free; }
    Object& operator[](std::size_t index) { return slots[index]; }
    void reset() { free = 0; }

    Object* allocate(int id) {
        auto* object = append(Object{});
        object->id = id;
        return object;
    }

    Object* append(Object&& object) {
        if (full()) {
            throw std::runtime_error("GC: semispace is out of memory");
        }
        slots[free] = std::move(object);
        return &slots[free++];
    }

private:
    std::vector<Object> slots;
    std::size_t free = 0;
};

class Semispaces {
public:
    explicit Semispaces(std::size_t capacity) : from(capacity), to(capacity) {}

    Object* copy(Object* object) {
        if (!object->forwarding) {
            object->forwarding = to.append(std::move(*object));
        }
        return object->forwarding;
    }

    void flip() {
        std::swap(from, to);
        to.reset();
    }

    Space from;
    Space to;
};

class CopyingGC {
public:
    explicit CopyingGC(std::size_t capacity) : spaces(capacity) {}

    Roots roots;

    Object* allocate(int id) {
        if (spaces.from.full()) {
            collect();
        }
        return spaces.from.allocate(id);
    }

    void add_child(Object* owner, Object* child) {
        owner->edges.push_back(child);
    }

    std::size_t size() const { return spaces.from.size(); }

    void collect() {
        for (auto*& root : roots) {
            root = copy(root);
        }
        for (std::size_t scan = 0; scan < spaces.to.size(); ++scan) {
            for (auto*& child : spaces.to[scan].edges) {
                child = copy(child);
            }
        }
        spaces.flip();
    }

private:
    Object* copy(Object* object) {
        return object ? spaces.copy(object) : nullptr;
    }

    Semispaces spaces;
};

class GenerationalGC {
public:
    GenerationalGC(std::size_t nursery_capacity, std::size_t old_threshold)
        : nursery(nursery_capacity), old_threshold(old_threshold) {}

    Roots roots;

    Object* allocate(int id) {
        if (nursery.from.full()) {
            minor_collect();
        }
        return nursery.from.allocate(id);
    }

    void set_child(Object* owner, std::size_t index, Object* child) {
        if (index == owner->edges.size()) {
            owner->edges.push_back(child);
        } else {
            owner->edges.at(index) = child;
        }
        refresh_remembered(owner);
    }

    std::size_t young_size() const { return nursery.from.size(); }
    std::size_t old_size() const { return old_heap.size(); }
    bool remembers(Object* object) const { return remembered.count(object) != 0; }

    void minor_collect() {
        const auto old_count = old_heap.size();
        for (auto*& root : roots) {
            root = evacuate(root);
        }

        auto previous = std::exchange(remembered, {});
        for (auto* owner : previous) {
            update_children(owner);
        }

        std::size_t scan = 0;
        std::size_t promoted_scan = old_count;
        while (scan < nursery.to.size() || promoted_scan < old_heap.size()) {
            if (scan < nursery.to.size()) {
                update_children(&nursery.to[scan++]);
            } else {
                update_children(old_heap[promoted_scan++].get());
            }
        }

        nursery.flip();
        // Major GC sees the updated roots and the new active nursery.
        if (old_heap.size() > old_count && old_heap.size() >= old_threshold) {
            major_collect();
        }
    }

    std::size_t major_collect() {
        auto old_roots = roots;
        for (std::size_t i = 0; i < nursery.from.size(); ++i) {
            const auto& children = nursery.from[i].children();
            old_roots.insert(old_roots.end(), children.begin(), children.end());
        }

        mark(old_roots, true);
        remembered.clear();
        const auto freed = sweep(old_heap);
        for (const auto& object : old_heap) {
            refresh_remembered(object.get());
        }
        return freed;
    }

private:
    static constexpr unsigned promotion_age = 2;

    void refresh_remembered(Object* owner) {
        if (!owner->old) {
            return;
        }
        const auto& edges = owner->children();
        const bool points_to_young = std::any_of(edges.begin(), edges.end(),
            [](const Object* child) { return child && !child->old; });
        if (points_to_young) {
            remembered.insert(owner);
        } else {
            remembered.erase(owner);
        }
    }

    void update_children(Object* owner) {
        for (auto*& child : owner->edges) {
            child = evacuate(child);
        }
        refresh_remembered(owner);
    }

    Object* evacuate(Object* object) {
        if (!object || object->old) {
            return object;
        }
        if (object->forwarding) {
            return object->forwarding;
        }
        if (++object->age < promotion_age) {
            return nursery.copy(object);
        }

        auto promoted = std::make_unique<Object>(std::move(*object));
        promoted->old = true;
        auto* destination = promoted.get();
        old_heap.push_back(std::move(promoted));
        object->forwarding = destination;
        return destination;
    }

    Semispaces nursery;
    OwnedObjects old_heap;
    std::unordered_set<Object*> remembered;
    std::size_t old_threshold;
};

void check_mark_sweep() {
    MarkSweep gc;
    auto* a = gc.allocate(1);
    auto* b = gc.allocate(2);
    auto* dead_a = gc.allocate(3);
    auto* dead_b = gc.allocate(4);
    gc.roots = {a, a, nullptr};
    gc.add_child(a, b);
    gc.add_child(a, nullptr);
    gc.add_child(b, a);
    gc.add_child(dead_a, dead_b);
    gc.add_child(dead_b, dead_a);

    const auto freed = gc.collect();
    assert(freed == 2 && gc.heap.size() == 2);
    const std::unordered_set<Object*> expected = {a, b};
    for (const auto& object : gc.heap) {
        assert(expected.count(object.get()) && !object->marked);
        for (auto* child : object->children()) {
            assert(!child || expected.count(child));
        }
    }
    const auto freed_again = gc.collect();
    assert(freed_again == 0);
    gc.roots.clear();
    const auto freed_after_unrooting = gc.collect();
    assert(freed_after_unrooting == 2 && gc.heap.empty());
    std::cout << "Mark-and-Sweep: reclaimed " << freed << " unreachable objects\n";
}

void check_copying() {
    CopyingGC gc(4);
    auto* a = gc.allocate(1);
    auto* b = gc.allocate(2);
    gc.roots = {a, a, nullptr};
    gc.add_child(a, b);
    gc.add_child(a, b);
    gc.add_child(b, a);
    gc.add_child(b, nullptr);
    gc.allocate(3);
    gc.allocate(4);

    gc.collect();
    assert(gc.size() == 2 && gc.roots[0] != a && gc.roots[0]->children()[0] != b);
    for (int pass = 0; pass < 2; ++pass) {
        a = gc.roots[0];
        b = a->children()[0];
        assert(a->id == 1 && b->id == 2);
        assert(gc.roots[1] == a && gc.roots[2] == nullptr);
        assert((a->children() == Roots{b, b}));
        assert((b->children() == Roots{a, nullptr}));
        if (pass == 0) {
            gc.allocate(5);
            gc.allocate(6);
            gc.allocate(7); // Triggers another collection and reuses the space.
            assert(gc.size() == 3);
        }
    }

    CopyingGC full(1);
    full.roots = {full.allocate(1)};
    bool out_of_memory = false;
    try {
        full.allocate(2);
    } catch (const std::runtime_error&) {
        out_of_memory = true;
    }
    assert(out_of_memory && full.size() == 1 && full.roots[0]->id == 1);
    full.roots.clear();
    const auto* recovered = full.allocate(3);
    assert(recovered->id == 3);
    std::cout << "Copying GC: preserved sharing and cycles, checked exhaustion\n";
}

void check_generational() {
    GenerationalGC gc(4, 3);
    gc.roots = {gc.allocate(1), gc.allocate(2)};
    gc.set_child(gc.roots[0], 0, gc.roots[1]);
    gc.set_child(gc.roots[1], 0, gc.roots[0]);
    gc.minor_collect();

    auto* young = gc.allocate(3);
    gc.set_child(gc.roots[0], 1, young);
    gc.set_child(young, 0, gc.roots[0]);
    gc.allocate(4);
    gc.allocate(5); // Full nursery triggers promotion of 1 and 2.
    assert(gc.old_size() == 2 && gc.young_size() == 2);

    auto* parent = gc.roots[0];
    auto* peer = gc.roots[1];
    assert(parent->old && peer->old && gc.remembers(parent));
    assert(parent->children()[0] == peer && peer->children()[0] == parent);
    auto* original_child = parent->children()[1];
    assert(!original_child->old && original_child->children()[0] == parent);

    // Keep the old cycle alive via a nursery object during automatic Major GC.
    auto* holder = gc.allocate(6);
    gc.set_child(holder, 0, peer);
    gc.roots = {holder};
    gc.minor_collect(); // 3 is reached only via the remembered parent.
    auto* promoted_child = parent->children()[1];
    assert(gc.old_size() == 3 && gc.young_size() == 1);
    assert(promoted_child->old && promoted_child->id == 3);
    assert(promoted_child->children()[0] == parent && !gc.remembers(parent));

    for (int id = 7; id < 47; ++id) {
        gc.allocate(id);
    }
    assert(gc.roots[0]->old && gc.roots[0]->children()[0] == peer);
    assert(gc.old_size() == 4);

    auto* transient = gc.allocate(47);
    gc.set_child(parent, 1, transient);
    assert(gc.remembers(parent));
    gc.set_child(parent, 1, nullptr);
    assert(!gc.remembers(parent));
    gc.set_child(parent, 1, transient);
    gc.roots.clear();

    auto* young_anchor = gc.allocate(48);
    gc.set_child(young_anchor, 0, peer);
    const auto first_major = gc.major_collect();
    assert(first_major == 2 && gc.old_size() == 2);
    assert(gc.remembers(parent) && parent->children()[1] == transient);
    assert(young_anchor->children()[0] == peer);

    gc.set_child(young_anchor, 0, nullptr);
    const auto second_major = gc.major_collect();
    assert(second_major == 2 && gc.old_size() == 0);
    gc.minor_collect(); // The remembered set must contain no freed objects.
    assert(gc.young_size() == 0);

    GenerationalGC pressure(2, 2);
    pressure.roots = {pressure.allocate(1)};
    pressure.minor_collect();
    pressure.minor_collect();
    auto* old_parent = pressure.roots[0];
    pressure.set_child(old_parent, 0, pressure.allocate(2));
    pressure.minor_collect();
    assert(pressure.young_size() == 1 && old_parent->children()[0]->id == 2);
    pressure.set_child(old_parent, 0, nullptr);
    pressure.roots = {pressure.allocate(3)};
    pressure.minor_collect();
    pressure.minor_collect(); // Promotion crosses the threshold and reclaims 1.
    assert(pressure.old_size() == 1 && pressure.roots[0]->id == 3);
    std::cout << "Generational GC: checked promotion, barrier and both collections\n";
}

int main() {
    check_mark_sweep();
    check_copying();
    check_generational();
}
