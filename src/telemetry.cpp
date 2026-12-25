#include "telemetry.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <string>
#include <system_error>

namespace coreprobe {

SharedTelemetry::SharedTelemetry() {
    const std::string name = "/coreprobe-" + std::to_string(getpid());
    // O_EXCL: never reuse an object that somebody else created.
    fd_ = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd_ < 0) throw std::system_error(errno, std::generic_category(), "shm_open");
    shm_unlink(name.c_str());

    void* memory = MAP_FAILED;
    if (ftruncate(fd_, sizeof(coreprobe_shared)) == 0) {
        memory = mmap(nullptr, sizeof(coreprobe_shared), PROT_READ | PROT_WRITE,
                      MAP_SHARED | MAP_POPULATE, fd_, 0);
    }
    if (memory == MAP_FAILED) {
        const int error = errno;
        close(fd_);
        throw std::system_error(error, std::generic_category(), "cannot map shared memory");
    }
    data_ = static_cast<coreprobe_shared*>(memory);  // zero-filled, so status is INIT
    data_->magic = COREPROBE_MAGIC;
    data_->abi_version = COREPROBE_ABI_VERSION;
}

SharedTelemetry::~SharedTelemetry() {
    munmap(data_, sizeof(coreprobe_shared));
    close(fd_);
}

}  // namespace coreprobe
