// Simulator: the setup page (remote/WebTcp.h) on the PC's loopback address, port RS_SIM_WEB_PORT
// (not set = the page cannot be started, so nothing listens by accident).
#include "remote/WebTcp.h"

#include <stdio.h>
#include <stdlib.h>

#if defined(_WIN32)
#include <winsock2.h>
typedef SOCKET Sock;
static void nonBlocking(Sock s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
static bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
static void closeSock(Sock s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int Sock;
#define INVALID_SOCKET (-1)
static void nonBlocking(Sock s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
static bool wouldBlock() { return errno == EWOULDBLOCK || errno == EAGAIN; }
static void closeSock(Sock s) { ::close(s); }
#endif

namespace webtcp {
namespace {
Sock g_listen = INVALID_SOCKET;
char g_host[32] = "";
}  // namespace

bool serve(uint16_t) {
    stop();
    const char* e = getenv("RS_SIM_WEB_PORT");
    const int port = e ? atoi(e) : 0;
    if (port <= 0) return false;
#if defined(_WIN32)
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
#endif
    g_listen = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listen == INVALID_SOCKET) return false;
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(g_listen, (sockaddr*)&a, sizeof(a)) != 0 || ::listen(g_listen, 4) != 0) { stop(); return false; }
    nonBlocking(g_listen);
    snprintf(g_host, sizeof(g_host), "127.0.0.1:%d", port);
    return true;
}

void stop() {
    if (g_listen != INVALID_SOCKET) closeSock(g_listen);
    g_listen = INVALID_SOCKET;
}

int next() {
    if (g_listen == INVALID_SOCKET) return -1;
    const Sock s = ::accept(g_listen, nullptr, nullptr);
    if (s == INVALID_SOCKET) return -1;
    nonBlocking(s);
    return (int)s;
}

int get(int s, char* buf, size_t cap) {
    const int r = ::recv((Sock)s, buf, (int)cap, 0);
    if (r > 0) return r;
    return r < 0 && wouldBlock() ? 0 : -1;
}

int put(int s, const char* buf, size_t n) {
    const int r = ::send((Sock)s, buf, (int)n, 0);
    if (r >= 0) return r;
    return wouldBlock() ? 0 : -1;
}

void drop(int s) { closeSock((Sock)s); }
const char* hostOverride() { return g_host; }

}  // namespace webtcp
