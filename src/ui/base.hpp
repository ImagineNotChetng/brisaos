#ifndef WINLINUX_UI_BASE_HPP
#define WINLINUX_UI_BASE_HPP

#include "canvas.hpp"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Placement new for -nostdinc++ builds (cannot include <new>). */
inline void *operator new(size_t, void *ptr) noexcept {
    return ptr;
}

namespace ui {

/* Lightweight freestanding type traits (replaces <type_traits> / <utility>). */
template <typename T> struct RemoveRef {
    using Type = T;
};
template <typename T> struct RemoveRef<T &> {
    using Type = T;
};
template <typename T> struct RemoveRef<T &&> {
    using Type = T;
};

template <typename T> constexpr typename RemoveRef<T>::Type &&move(T &&v) noexcept {
    return static_cast<typename RemoveRef<T>::Type &&>(v);
}

template <typename T> void swap(T &a, T &b) noexcept {
    T tmp = ui::move(a);
    a = ui::move(b);
    b = ui::move(tmp);
}

template <typename T> constexpr T min(T a, T b) noexcept {
    return a < b ? a : b;
}

template <typename T> constexpr T max(T a, T b) noexcept {
    return a > b ? a : b;
}

template <typename T> constexpr T clamp(T v, T lo, T hi) noexcept {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Returns monotonic clock time in milliseconds. */
uint64_t monotonic_ms();

/* Converts logical coordinate to physical pixels for scale_120 (120 = 100%). */
inline int32_t scale_to_phys(int32_t logical, uint32_t scale_120) {
    if (scale_120 <= 120u) {
        return logical;
    }
    int64_t n = static_cast<int64_t>(logical) * static_cast<int64_t>(scale_120);
    if (n >= 0) {
        return static_cast<int32_t>((n + 60) / 120);
    }
    return -static_cast<int32_t>((-n + 60) / 120);
}

/* Converts physical pixels to logical coordinates for scale_120 (120 = 100%). */
inline int32_t phys_to_logical(int32_t phys, uint32_t scale_120) {
    if (scale_120 <= 120u) {
        return phys;
    }
    int64_t n = static_cast<int64_t>(phys) * 120;
    int64_t half = static_cast<int64_t>(scale_120) / 2;
    if (n >= 0) {
        return static_cast<int32_t>((n + half) / static_cast<int64_t>(scale_120));
    }
    return -static_cast<int32_t>((-n + half) / static_cast<int64_t>(scale_120));
}

/* Minimal growable typed array supporting both trivial and non-trivial elements. */
template <typename T> class Vec {
  public:
    Vec() : data_(nullptr), size_(0), cap_(0) {}

    ~Vec() {
        clear();
        free(data_);
    }

    Vec(const Vec &other) : data_(nullptr), size_(0), cap_(0) {
        if (other.size_ > 0 && reserve(other.size_)) {
            for (size_t i = 0; i < other.size_; i++) {
                ::new (static_cast<void *>(&data_[i])) T(other.data_[i]);
            }
            size_ = other.size_;
        }
    }

    Vec &operator=(const Vec &other) {
        if (this == &other) {
            return *this;
        }
        clear();
        if (other.size_ > 0 && reserve(other.size_)) {
            for (size_t i = 0; i < other.size_; i++) {
                ::new (static_cast<void *>(&data_[i])) T(other.data_[i]);
            }
            size_ = other.size_;
        }
        return *this;
    }

    Vec(Vec &&other) noexcept : data_(other.data_), size_(other.size_), cap_(other.cap_) {
        other.data_ = nullptr;
        other.size_ = 0;
        other.cap_ = 0;
    }

    Vec &operator=(Vec &&other) noexcept {
        if (this == &other) {
            return *this;
        }
        clear();
        free(data_);
        data_ = other.data_;
        size_ = other.size_;
        cap_ = other.cap_;
        other.data_ = nullptr;
        other.size_ = 0;
        other.cap_ = 0;
        return *this;
    }

    size_t size() const { return size_; }
    size_t capacity() const { return cap_; }
    bool empty() const { return size_ == 0; }
    T *data() { return data_; }
    const T *data() const { return data_; }

    T &operator[](size_t i) { return data_[i]; }
    const T &operator[](size_t i) const { return data_[i]; }
    T &front() { return data_[0]; }
    const T &front() const { return data_[0]; }
    T &back() { return data_[size_ - 1]; }
    const T &back() const { return data_[size_ - 1]; }

    T *begin() { return data_; }
    T *end() { return data_ + size_; }
    const T *begin() const { return data_; }
    const T *end() const { return data_ + size_; }

    bool reserve(size_t new_cap) {
        if (new_cap <= cap_) {
            return true;
        }
        if (new_cap > (static_cast<size_t>(-1) / sizeof(T))) {
            return false;
        }
        T *next = static_cast<T *>(malloc(new_cap * sizeof(T)));
        if (!next) {
            return false;
        }
        for (size_t i = 0; i < size_; i++) {
            ::new (static_cast<void *>(&next[i])) T(ui::move(data_[i]));
            data_[i].~T();
        }
        free(data_);
        data_ = next;
        cap_ = new_cap;
        return true;
    }

    bool push_back(const T &value) {
        if (size_ == cap_) {
            size_t next_cap = cap_ ? cap_ * 2 : 8;
            if (!reserve(next_cap)) {
                return false;
            }
        }
        ::new (static_cast<void *>(&data_[size_])) T(value);
        size_++;
        return true;
    }

    bool push_back(T &&value) {
        if (size_ == cap_) {
            size_t next_cap = cap_ ? cap_ * 2 : 8;
            if (!reserve(next_cap)) {
                return false;
            }
        }
        ::new (static_cast<void *>(&data_[size_])) T(ui::move(value));
        size_++;
        return true;
    }

    bool insert(size_t index, T &&value) {
        if (index > size_) {
            index = size_;
        }
        if (size_ == cap_) {
            size_t next_cap = cap_ ? cap_ * 2 : 8;
            if (!reserve(next_cap)) {
                return false;
            }
        }
        if (index < size_) {
            ::new (static_cast<void *>(&data_[size_])) T(ui::move(data_[size_ - 1]));
            for (size_t i = size_ - 1; i > index; i--) {
                data_[i] = ui::move(data_[i - 1]);
            }
            data_[index] = ui::move(value);
        } else {
            ::new (static_cast<void *>(&data_[size_])) T(ui::move(value));
        }
        size_++;
        return true;
    }

    bool insert(size_t index, const T &value) {
        T copy(value);
        return insert(index, ui::move(copy));
    }

    void pop_back() {
        if (size_ > 0) {
            size_--;
            data_[size_].~T();
        }
    }

    void erase(size_t index) {
        if (index >= size_) {
            return;
        }
        for (size_t i = index; i + 1 < size_; i++) {
            data_[i] = ui::move(data_[i + 1]);
        }
        size_--;
        data_[size_].~T();
    }

    void clear() {
        for (size_t i = 0; i < size_; i++) {
            data_[i].~T();
        }
        size_ = 0;
    }

  private:
    T *data_;
    size_t size_;
    size_t cap_;
};

/* Owned null-terminated UTF-8 string. c_str() is always valid and non-null. */
class String {
  public:
    static constexpr size_t NPOS = static_cast<size_t>(-1);

    String();
    String(const char *s);
    String(const char *s, size_t len);
    String(const String &other);
    String(String &&other) noexcept;
    ~String();

    String &operator=(const String &other);
    String &operator=(String &&other) noexcept;
    String &operator=(const char *s);

    const char *c_str() const { return data_ ? data_ : ""; }
    char *mutable_data() { return data_; }
    size_t size() const { return size_; }
    size_t length() const { return size_; }
    bool empty() const { return size_ == 0; }

    char operator[](size_t i) const { return c_str()[i]; }

    void clear();
    bool reserve(size_t cap);
    bool assign(const char *s, size_t len);
    bool assign(const char *s);
    bool append(const char *s, size_t len);
    bool append(const char *s);
    bool append(const String &other);
    bool push_back(char c);
    bool insert(size_t pos, const char *s, size_t len);
    bool insert(size_t pos, const char *s);
    void erase(size_t pos, size_t count);

    String substr(size_t pos, size_t count = NPOS) const;
    size_t find(const char *needle, size_t start = 0) const;
    bool starts_with(const char *prefix) const;
    bool ends_with(const char *suffix) const;
    int compare(const char *other) const;

    bool operator==(const String &other) const;
    bool operator!=(const String &other) const { return !(*this == other); }
    bool operator==(const char *other) const;
    bool operator!=(const char *other) const { return !(*this == other); }

    /* Formats a printf-style string into a new ui::String. */
    static String format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

  private:
    char *data_;
    size_t size_;
    size_t cap_;
};

/* Type-erased callable with 32-byte inline storage (replaces std::function without RTTI/STL). */
template <typename Sig> class Callback;

template <typename Ret, typename... Args> class Callback<Ret(Args...)> {
  public:
    Callback() : ops_(nullptr) {}
    Callback(decltype(nullptr)) : ops_(nullptr) {}

    ~Callback() { reset(); }

    Callback(const Callback &other) : ops_(nullptr) {
        if (other.ops_) {
            other.ops_->copy(&storage_, &other.storage_);
            ops_ = other.ops_;
        }
    }

    Callback &operator=(const Callback &other) {
        if (this == &other) {
            return *this;
        }
        reset();
        if (other.ops_) {
            other.ops_->copy(&storage_, &other.storage_);
            ops_ = other.ops_;
        }
        return *this;
    }

    Callback(Callback &&other) noexcept : ops_(nullptr) {
        if (other.ops_) {
            other.ops_->move(&storage_, &other.storage_);
            ops_ = other.ops_;
            other.ops_ = nullptr;
        }
    }

    Callback &operator=(Callback &&other) noexcept {
        if (this == &other) {
            return *this;
        }
        reset();
        if (other.ops_) {
            other.ops_->move(&storage_, &other.storage_);
            ops_ = other.ops_;
            other.ops_ = nullptr;
        }
        return *this;
    }

    Callback &operator=(decltype(nullptr)) {
        reset();
        return *this;
    }

    template <typename F> Callback(F fn) : ops_(nullptr) { assign_fn(ui::move(fn)); }

    template <typename F> Callback &operator=(F fn) {
        reset();
        assign_fn(ui::move(fn));
        return *this;
    }

    explicit operator bool() const { return ops_ != nullptr; }

    void reset() {
        if (ops_) {
            ops_->destroy(&storage_);
            ops_ = nullptr;
        }
    }

    Ret operator()(Args... args) const {
        return ops_->invoke(&storage_, static_cast<Args &&>(args)...);
    }

  private:
    static constexpr size_t INLINE_SIZE = 32;

    struct alignas(alignof(void *)) Storage {
        uint8_t bytes[INLINE_SIZE];
    };

    struct Ops {
        Ret (*invoke)(const Storage *, Args &&...);
        void (*copy)(Storage *dst, const Storage *src);
        void (*move)(Storage *dst, Storage *src);
        void (*destroy)(Storage *s);
    };

    template <typename F, bool Inline> struct Model;

    template <typename F> struct Model<F, true> {
        static Ret invoke(const Storage *s, Args &&...args) {
            const F *f = reinterpret_cast<const F *>(s->bytes);
            return (*const_cast<F *>(f))(static_cast<Args &&>(args)...);
        }
        static void copy(Storage *dst, const Storage *src) {
            const F *f = reinterpret_cast<const F *>(src->bytes);
            ::new (static_cast<void *>(dst->bytes)) F(*f);
        }
        static void move(Storage *dst, Storage *src) {
            F *f = reinterpret_cast<F *>(src->bytes);
            ::new (static_cast<void *>(dst->bytes)) F(ui::move(*f));
            f->~F();
        }
        static void destroy(Storage *s) {
            F *f = reinterpret_cast<F *>(s->bytes);
            f->~F();
        }
        static const Ops *table() {
            static const Ops ops = {&invoke, &copy, &move, &destroy};
            return &ops;
        }
    };

    template <typename F> struct Model<F, false> {
        static F *get_ptr(const Storage *s) {
            F *p = nullptr;
            memcpy(&p, s->bytes, sizeof(p));
            return p;
        }
        static void set_ptr(Storage *s, F *p) { memcpy(s->bytes, &p, sizeof(p)); }
        static Ret invoke(const Storage *s, Args &&...args) {
            return (*get_ptr(s))(static_cast<Args &&>(args)...);
        }
        static void copy(Storage *dst, const Storage *src) {
            F *orig = get_ptr(src);
            F *p = static_cast<F *>(malloc(sizeof(F)));
            if (p) {
                ::new (static_cast<void *>(p)) F(*orig);
            }
            set_ptr(dst, p);
        }
        static void move(Storage *dst, Storage *src) {
            set_ptr(dst, get_ptr(src));
            set_ptr(src, nullptr);
        }
        static void destroy(Storage *s) {
            F *p = get_ptr(s);
            if (p) {
                p->~F();
                free(p);
            }
            set_ptr(s, nullptr);
        }
        static const Ops *table() {
            static const Ops ops = {&invoke, &copy, &move, &destroy};
            return &ops;
        }
    };

    template <typename F> void assign_fn(F fn) {
        constexpr bool fits = sizeof(F) <= INLINE_SIZE && alignof(F) <= alignof(Storage);
        if constexpr (fits) {
            ::new (static_cast<void *>(storage_.bytes)) F(ui::move(fn));
            ops_ = Model<F, true>::table();
        } else {
            F *p = static_cast<F *>(malloc(sizeof(F)));
            if (!p) {
                return;
            }
            ::new (static_cast<void *>(p)) F(ui::move(fn));
            Model<F, false>::set_ptr(&storage_, p);
            ops_ = Model<F, false>::table();
        }
    }

    Storage storage_;
    const Ops *ops_;
};

/* Tracks bounded damaged rectangles for incremental repaints. */
class DamageTracker {
  public:
    static constexpr size_t MAX_RECTS = 32;

    DamageTracker() : count_(0), full_(false) {}

    void clear() {
        count_ = 0;
        full_ = false;
    }

    bool empty() const { return !full_ && count_ == 0; }
    bool full() const { return full_; }
    size_t count() const { return count_; }
    const gfx::Rect *rects() const { return rects_; }

    void add_all() {
        full_ = true;
        count_ = 0;
    }

    void add(gfx::Rect r);
    void union_with(const DamageTracker &other);

    /* Returns the clamped bounding box covering all tracked damage inside bounds. */
    gfx::Rect bounding_rect(gfx::Rect bounds) const;

  private:
    gfx::Rect rects_[MAX_RECTS];
    size_t count_;
    bool full_;
};

} // namespace ui

#endif
