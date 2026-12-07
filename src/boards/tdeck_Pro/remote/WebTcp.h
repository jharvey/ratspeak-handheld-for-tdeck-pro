#pragma once
// The few TCP calls the setup page needs, all non-blocking. On the radio: lwIP (WebTcp.cpp).
// In the simulator: the PC's loopback address, port RS_SIM_WEB_PORT (sim/shim/src/webtcp_sim.cpp).
#include <stddef.h>
#include <stdint.h>

namespace webtcp {

bool serve(uint16_t port);                  // listen; false = no socket / port taken
void stop();                                // stop listening (open connections: drop them first)
int  next();                                // a new connection, or -1
int  get(int s, char* buf, size_t cap);     // bytes, 0 = nothing yet, -1 = closed
int  put(int s, const char* buf, size_t n); // bytes taken (0 = full for now), -1 = closed
void drop(int s);
// Simulator: "127.0.0.1:<port>", the address the page is really at. Radio: nullptr.
const char* hostOverride();

}  // namespace webtcp
