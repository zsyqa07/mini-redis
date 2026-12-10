#pragma once

#include <cstdint>

namespace mini_redis::net {

int      createNonblockingSocket();
void     setReuseAddr(int fd);
void     bindListen(int fd, uint16_t port, int backlog = 128);
uint16_t localPort(int fd);
int      acceptNonblocking(int listenFd);

}   //namespace rte::net