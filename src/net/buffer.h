#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace mini_redis {

// 网络读写缓冲区。
// 用两个下标（而非 erase）来区分可读/可写区域，避免每次读都搬移内存。
//
//  | 0 | 已读废弃 | readerIndex_ | 可读数据 | writerIndex_ | 可写空间 |
class Buffer {
public:
    static constexpr size_t kInitialSize = 1024;

    explicit Buffer(size_t initialSize = kInitialSize);

    size_t readableBytes() const;    // writerIndex_ - readerIndex_
    size_t writableBytes() const;    // size - writerIndex_
    size_t prependableBytes() const; // readerIndex_

    const char* peek() const;        // 指向可读数据开头

    // 消费 len 字节
    void retrieve(size_t len);
    void retrieveAll();
    std::string retrieveAllAsString();

    // 追加数据,必要时扩容
    void append(const char* data, size_t len);

    char*  beginWrite();             // 指向可写区开头
    void   hasWritten(size_t len);   // 告诉 buffer 已写入 len 字节

    // 从 fd 读数据到 buffer，返回读到的字节数。
    // 出错时把 errno 写入 savedErrno 并返回 0。
    size_t readFd(int fd, int* savedErrno);

private:
    void ensureWritable(size_t len);
    void makeSpace(size_t len);

    std::vector<char> buffer_;
    size_t            readerIndex_;
    size_t            writerIndex_;
};

} // namespace mini_redis