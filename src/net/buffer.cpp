#include "net/buffer.h"

#include <sys/uio.h>
#include <unistd.h>

#include <cassert>
#include <cerrno>
#include <cstring>

namespace mini_redis {

Buffer::Buffer(size_t initialSize)
    : buffer_(initialSize), readerIndex_(0), writerIndex_(0) {
    assert(readableBytes() == 0);
    assert(writableBytes() == initialSize);
    assert(prependableBytes() == 0);
}

size_t Buffer::readableBytes() const { return writerIndex_ - readerIndex_; }
size_t Buffer::writableBytes() const { return buffer_.size() - writerIndex_; }
size_t Buffer::prependableBytes() const { return readerIndex_; }

const char* Buffer::peek() const { return buffer_.data() + readerIndex_; }

void Buffer::retrieve(size_t len) {
    assert(len <= readableBytes());
    if (len < readableBytes()) {
        readerIndex_ += len;      // 只推进读指针，不搬数据
    } else {
        retrieveAll();
    }
}

void Buffer::retrieveAll() {
    readerIndex_ = 0;
    writerIndex_ = 0;
}

std::string Buffer::retrieveAllAsString() {
    std::string s(peek(), readableBytes());
    retrieveAll();
    return s;
}

void Buffer::append(const char* data, size_t len) {
    ensureWritable(len);
    std::memcpy(beginWrite(), data, len);
    hasWritten(len);
}

char* Buffer::beginWrite() { return buffer_.data() + writerIndex_; }

void Buffer::hasWritten(size_t len) {
    assert(len <= writableBytes());
    writerIndex_ += len;
}

void Buffer::ensureWritable(size_t len) {
    if (writableBytes() < len) {
        makeSpace(len);
    }
    assert(writableBytes() >= len);
}

void Buffer::makeSpace(size_t len) {
    // 目标：让可写区至少有 len 字节
    if (writableBytes() + prependableBytes() < len) {
        // 总容量都不够：扩容
        buffer_.resize(writerIndex_ + len);
    } else {
        // 总容量够，只是尾部不够：把可读数据搬到开头，回收前面的废弃空间
        const size_t readable = readableBytes();
        std::memmove(buffer_.data(), buffer_.data() + readerIndex_, readable);
        readerIndex_ = 0;
        writerIndex_ = readable;
    }
    assert(writableBytes() >= len);
}

size_t Buffer::readFd(int fd, int* savedErrno) {
    // 栈上备用缓冲：一次 readv 最多能拿到 writable + 64KB
    char extrabuf[65536];

    struct iovec vec[2];
    const size_t writable = writableBytes();

    vec[0].iov_base = beginWrite();
    vec[0].iov_len  = writable;
    vec[1].iov_base = extrabuf;
    vec[1].iov_len  = sizeof extrabuf;

    // 可写空间已经比 extrabuf 大时，第二块用不上，少传一个 iovec
    const int iovcnt = (writable < sizeof extrabuf) ? 2 : 1;
    const ssize_t n = ::readv(fd, vec, iovcnt);

    if (n < 0) {
        *savedErrno = errno;                 // EAGAIN / EINTR / 真错误由调用方判断
        return 0;
    }
    if (static_cast<size_t>(n) <= writable) {
        writerIndex_ += static_cast<size_t>(n);   // 全落在缓冲区里
    } else {
        writerIndex_ = buffer_.size();            // 第一块填满了
        append(extrabuf, static_cast<size_t>(n) - writable);  // 剩下的从栈缓冲补
    }
    return static_cast<size_t>(n);
}

} // namespace mini_redis