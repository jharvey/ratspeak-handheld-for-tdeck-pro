// Setup page sockets on the radio: see WebTcp.h.
#include "WebTcp.h"

#if !defined(SIMULATOR)
#include <errno.h>
#include <lwip/sockets.h>
#include <string.h>

namespace webtcp {
namespace {
int g_listen = -1;
void nonBlocking(int s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK); }
}  // namespace

bool serve(uint16_t port) {
    stop();
    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listen < 0) return false;
    int on = 1;
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g_listen, (sockaddr*)&a, sizeof(a)) < 0 || listen(g_listen, 3) < 0) { stop(); return false; }
    nonBlocking(g_listen);
    return true;
}

void stop() {
    if (g_listen >= 0) close(g_listen);
    g_listen = -1;
}

int next() {
    if (g_listen < 0) return -1;
    const int s = accept(g_listen, nullptr, nullptr);
    if (s >= 0) nonBlocking(s);
    return s;
}

int get(int s, char* buf, size_t cap) {
    const int r = recv(s, buf, cap, MSG_DONTWAIT);
    if (r > 0) return r;
    return r < 0 && (errno == EWOULDBLOCK || errno == EAGAIN) ? 0 : -1;
}

int put(int s, const char* buf, size_t n) {
    const int r = send(s, buf, n, MSG_DONTWAIT);
    if (r >= 0) return r;
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == ENOMEM ? 0 : -1;
}

void drop(int s) { close(s); }
const char* hostOverride() { return nullptr; }

}  // namespace webtcp
#endif
