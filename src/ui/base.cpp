#include "base.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Freestanding C++17 heap runtime glue for -nostdinc++ static musl binaries. */
void *operator new(size_t size) {
    return malloc(size ? size : 1u);
}

void *operator new[](size_t size) {
    return malloc(size ? size : 1u);
}

void operator delete(void *ptr) noexcept {
    free(ptr);
}

void operator delete(void *ptr, size_t) noexcept {
    free(ptr);
}

void operator delete[](void *ptr) noexcept {
    free(ptr);
}

void operator delete[](void *ptr, size_t) noexcept {
    free(ptr);
}

extern "C" void __cxa_pure_virtual() {
    abort();
}

namespace ui {

uint64_t monotonic_ms() {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(ts.tv_sec) * 1000ull +
           static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
}

String::String() : data_(nullptr), size_(0), cap_(0) {}

String::String(const char *s) : data_(nullptr), size_(0), cap_(0) {
    if (s) {
        assign(s, strlen(s));
    }
}

String::String(const char *s, size_t len) : data_(nullptr), size_(0), cap_(0) {
    if (s && len > 0) {
        assign(s, len);
    }
}

String::String(const String &other) : data_(nullptr), size_(0), cap_(0) {
    if (other.size_ > 0) {
        assign(other.data_, other.size_);
    }
}

String::String(String &&other) noexcept
    : data_(other.data_), size_(other.size_), cap_(other.cap_) {
    other.data_ = nullptr;
    other.size_ = 0;
    other.cap_ = 0;
}

String::~String() {
    free(data_);
}

String &String::operator=(const String &other) {
    if (this == &other) {
        return *this;
    }
    if (other.size_ == 0) {
        clear();
    } else {
        assign(other.data_, other.size_);
    }
    return *this;
}

String &String::operator=(String &&other) noexcept {
    if (this == &other) {
        return *this;
    }
    free(data_);
    data_ = other.data_;
    size_ = other.size_;
    cap_ = other.cap_;
    other.data_ = nullptr;
    other.size_ = 0;
    other.cap_ = 0;
    return *this;
}

String &String::operator=(const char *s) {
    if (!s || *s == '\0') {
        clear();
    } else {
        assign(s, strlen(s));
    }
    return *this;
}

void String::clear() {
    size_ = 0;
    if (data_) {
        data_[0] = '\0';
    }
}

bool String::reserve(size_t cap) {
    if (cap <= cap_) {
        return true;
    }
    if (cap >= static_cast<size_t>(-1) - 1u) {
        return false;
    }
    size_t next_cap = cap_ ? cap_ : 16u;
    while (next_cap < cap) {
        if (next_cap > (static_cast<size_t>(-1) / 2u)) {
            next_cap = cap;
            break;
        }
        next_cap *= 2u;
    }
    char *next = static_cast<char *>(realloc(data_, next_cap + 1u));
    if (!next) {
        return false;
    }
    data_ = next;
    cap_ = next_cap;
    data_[size_] = '\0';
    return true;
}

bool String::assign(const char *s, size_t len) {
    if (!s || len == 0) {
        clear();
        return true;
    }
    /* Guard aliasing when s points inside our own buffer. */
    if (data_ && s >= data_ && s < data_ + cap_) {
        char *tmp = static_cast<char *>(malloc(len + 1u));
        if (!tmp) {
            return false;
        }
        memcpy(tmp, s, len);
        tmp[len] = '\0';
        free(data_);
        data_ = tmp;
        size_ = len;
        cap_ = len;
        return true;
    }
    if (!reserve(len)) {
        return false;
    }
    memcpy(data_, s, len);
    size_ = len;
    data_[size_] = '\0';
    return true;
}

bool String::assign(const char *s) {
    return assign(s, s ? strlen(s) : 0u);
}

bool String::append(const char *s, size_t len) {
    if (!s || len == 0) {
        return true;
    }
    if (size_ > static_cast<size_t>(-1) - len - 1u) {
        return false;
    }
    /* Guard self-append. */
    if (data_ && s >= data_ && s < data_ + cap_) {
        String copy(s, len);
        return append(copy.c_str(), copy.size());
    }
    if (!reserve(size_ + len)) {
        return false;
    }
    memcpy(data_ + size_, s, len);
    size_ += len;
    data_[size_] = '\0';
    return true;
}

bool String::append(const char *s) {
    return append(s, s ? strlen(s) : 0u);
}

bool String::append(const String &other) {
    return append(other.c_str(), other.size());
}

bool String::push_back(char c) {
    return append(&c, 1u);
}

bool String::insert(size_t pos, const char *s, size_t len) {
    if (!s || len == 0) {
        return true;
    }
    if (pos > size_) {
        pos = size_;
    }
    if (size_ > static_cast<size_t>(-1) - len - 1u) {
        return false;
    }
    if (data_ && s >= data_ && s < data_ + cap_) {
        String copy(s, len);
        return insert(pos, copy.c_str(), copy.size());
    }
    if (!reserve(size_ + len)) {
        return false;
    }
    memmove(data_ + pos + len, data_ + pos, size_ - pos);
    memcpy(data_ + pos, s, len);
    size_ += len;
    data_[size_] = '\0';
    return true;
}

bool String::insert(size_t pos, const char *s) {
    return insert(pos, s, s ? strlen(s) : 0u);
}

void String::erase(size_t pos, size_t count) {
    if (pos >= size_ || count == 0) {
        return;
    }
    if (count > size_ - pos) {
        count = size_ - pos;
    }
    memmove(data_ + pos, data_ + pos + count, size_ - pos - count);
    size_ -= count;
    data_[size_] = '\0';
}

String String::substr(size_t pos, size_t count) const {
    if (pos >= size_) {
        return String();
    }
    size_t avail = size_ - pos;
    size_t len = (count == NPOS || count > avail) ? avail : count;
    return String(c_str() + pos, len);
}

size_t String::find(const char *needle, size_t start) const {
    if (!needle || start > size_) {
        return NPOS;
    }
    size_t nlen = strlen(needle);
    if (nlen == 0) {
        return start;
    }
    if (nlen > size_ - start) {
        return NPOS;
    }
    const char *base = c_str();
    const char *hit = strstr(base + start, needle);
    return hit ? static_cast<size_t>(hit - base) : NPOS;
}

bool String::starts_with(const char *prefix) const {
    if (!prefix) {
        return true;
    }
    size_t plen = strlen(prefix);
    return plen <= size_ && memcmp(c_str(), prefix, plen) == 0;
}

bool String::ends_with(const char *suffix) const {
    if (!suffix) {
        return true;
    }
    size_t slen = strlen(suffix);
    return slen <= size_ && memcmp(c_str() + size_ - slen, suffix, slen) == 0;
}

int String::compare(const char *other) const {
    return strcmp(c_str(), other ? other : "");
}

bool String::operator==(const String &other) const {
    return size_ == other.size_ && (size_ == 0 || memcmp(c_str(), other.c_str(), size_) == 0);
}

bool String::operator==(const char *other) const {
    return compare(other) == 0;
}

String String::format(const char *fmt, ...) {
    if (!fmt) {
        return String();
    }
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int needed = vsnprintf(nullptr, 0, fmt, ap);
    va_end(ap);
    if (needed <= 0) {
        va_end(ap2);
        return String();
    }
    String out;
    if (!out.reserve(static_cast<size_t>(needed))) {
        va_end(ap2);
        return String();
    }
    vsnprintf(out.data_, static_cast<size_t>(needed) + 1u, fmt, ap2);
    out.size_ = static_cast<size_t>(needed);
    va_end(ap2);
    return out;
}

void DamageTracker::add(gfx::Rect r) {
    if (full_ || r.empty()) {
        return;
    }
    /* Skip if already completely contained in an existing rect, or merge overlapping rects. */
    for (size_t i = 0; i < count_; i++) {
        gfx::Rect &e = rects_[i];
        if (r.x >= e.x && r.y >= e.y && r.right() <= e.right() && r.bottom() <= e.bottom()) {
            return;
        }
        if (e.x >= r.x && e.y >= r.y && e.right() <= r.right() && e.bottom() <= r.bottom()) {
            e = r;
            return;
        }
    }
    if (count_ < MAX_RECTS) {
        rects_[count_++] = r;
        return;
    }
    /* Collapse into single bounding box on overflow so no damage is ever dropped. */
    int64_t x0 = r.x;
    int64_t y0 = r.y;
    int64_t x1 = r.right();
    int64_t y1 = r.bottom();
    for (size_t i = 0; i < count_; i++) {
        if (rects_[i].x < x0) x0 = rects_[i].x;
        if (rects_[i].y < y0) y0 = rects_[i].y;
        if (rects_[i].right() > x1) x1 = rects_[i].right();
        if (rects_[i].bottom() > y1) y1 = rects_[i].bottom();
    }
    rects_[0] = gfx::Rect{static_cast<int32_t>(x0), static_cast<int32_t>(y0),
                          static_cast<int32_t>(x1 - x0), static_cast<int32_t>(y1 - y0)};
    count_ = 1;
}

void DamageTracker::union_with(const DamageTracker &other) {
    if (full_ || other.empty()) {
        return;
    }
    if (other.full_) {
        add_all();
        return;
    }
    for (size_t i = 0; i < other.count_; i++) {
        add(other.rects_[i]);
    }
}

gfx::Rect DamageTracker::bounding_rect(gfx::Rect bounds) const {
    if (bounds.empty() || empty()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (full_) {
        return bounds;
    }
    bool any = false;
    int64_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    for (size_t i = 0; i < count_; i++) {
        gfx::Rect c = rects_[i].intersect(bounds);
        if (c.empty()) {
            continue;
        }
        if (!any) {
            x0 = c.x;
            y0 = c.y;
            x1 = c.right();
            y1 = c.bottom();
            any = true;
        } else {
            if (c.x < x0) x0 = c.x;
            if (c.y < y0) y0 = c.y;
            if (c.right() > x1) x1 = c.right();
            if (c.bottom() > y1) y1 = c.bottom();
        }
    }
    if (!any || x1 <= x0 || y1 <= y0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{static_cast<int32_t>(x0), static_cast<int32_t>(y0),
                     static_cast<int32_t>(x1 - x0), static_cast<int32_t>(y1 - y0)};
}

} // namespace ui
