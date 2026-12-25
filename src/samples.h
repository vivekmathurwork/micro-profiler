// What the monitor records, and the buffers it records into.
#pragma once

#include <sys/mman.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <system_error>

namespace coreprobe {

struct Sample {
    std::uint64_t time_ns;  // since the program started
    std::uint64_t rss_bytes;
    std::uint64_t cpu_ns;   // CPU time used so far, all threads
    std::int64_t value;
    std::uint32_t phase;
    std::uint32_t status;
};
static_assert(sizeof(Sample) == 40, "Sample should have no padding");

// One change of the program's CPU clock.
struct CpuUpdate {
    std::uint64_t time_ns;
    std::uint64_t cpu_ns;
};

// A fixed-size array whose memory is mapped and touched up front, so storing an
// item never allocates or takes a page fault.
template <typename T>
class FixedBuffer {
public:
    explicit FixedBuffer(std::size_t capacity) : capacity_(capacity) {
        const std::size_t bytes = capacity * sizeof(T);
        void* memory =
            mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (memory == MAP_FAILED) {
            throw std::system_error(errno, std::generic_category(), "cannot allocate a buffer");
        }
        data_ = static_cast<T*>(memory);
        // Touch every page now. Huge pages make this much faster where available.
        madvise(memory, bytes, MADV_HUGEPAGE);
        volatile char* view = static_cast<char*>(memory);
        for (std::size_t offset = 0; offset < bytes; offset += 4096) view[offset] = 0;
    }
    ~FixedBuffer() { munmap(data_, capacity_ * sizeof(T)); }
    FixedBuffer(const FixedBuffer&) = delete;
    FixedBuffer& operator=(const FixedBuffer&) = delete;

    // Returns false when the buffer is full.
    bool push(const T& item) {
        if (size_ == capacity_) return false;
        data_[size_++] = item;
        return true;
    }
    std::size_t size() const { return size_; }
    T& operator[](std::size_t i) { return data_[i]; }
    const T& operator[](std::size_t i) const { return data_[i]; }

private:
    T* data_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t size_ = 0;
};

using SampleBuffer = FixedBuffer<Sample>;
using CpuUpdateBuffer = FixedBuffer<CpuUpdate>;

}  // namespace coreprobe
