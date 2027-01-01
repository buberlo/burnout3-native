#include "port_map.h"

#include "online_link.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#ifdef __APPLE__
#include <TargetConditionals.h>
#if !TARGET_OS_IPHONE
#include <net/route.h>   // R7: the default route (sysctl NET_RT_FLAGS)
#include <sys/sysctl.h>
#include <cstddef>
#include <vector>
#endif
#endif
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace b3native::portmap {

namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t kMaxHttp = 64 * 1024;   // a description or SOAP answer: larger is refused

void put16(std::string& s, unsigned v) { s += static_cast<char>(v >> 8 & 255); s += static_cast<char>(v & 255); }
void put32(std::string& s, std::uint32_t v) { for (int i = 3; i >= 0; --i) s += static_cast<char>(v >> (8 * i)); }
unsigned get16(const std::string& s, std::size_t at) { return static_cast<unsigned>(static_cast<unsigned char>(s[at])) << 8 | static_cast<unsigned char>(s[at + 1]); }
std::uint32_t get32(const std::string& s, std::size_t at) { return static_cast<std::uint32_t>(get16(s, at)) << 16 | get16(s, at + 2); }

}  // namespace
bool answers_from(std::uint32_t ip, std::uint16_t port, std::uint32_t gateway, std::uint32_t fi, std::uint16_t fp) {
    if ((ip >> 28) == 0xE) return gateway ? fi == gateway : fi != 0;   // (multicast: the router answers from its own address and port)
    return fi == ip && fp == port;
}
namespace {
// (review: a stop while the ports are being opened ends the attempt at once -- the HostMapping thread's flag, read
//  by each UDP wait; removals of what was made run with it cleared)
thread_local const std::atomic<bool>* t_abort = nullptr;
bool aborted() { return t_abort && t_abort->load(); }
struct NoAbort {   // (a scope whose UDP requests run to their end: a cleanup)
    const std::atomic<bool>* was = t_abort;
    NoAbort() { t_abort = nullptr; }
    ~NoAbort() { t_abort = was; }
};
// one UDP request, answered by a datagram that `accept` takes from (ip, port) -- or, to a multicast group, from the
// gateway (answers_from; *responder: who answered); resent with the delay doubled
bool udp_ask(std::uint32_t ip, std::uint16_t port, const std::string& req, int timeout_ms, bool (*accept)(const std::string&, const void*),
             const void* ctx, std::string* answer, std::uint32_t gateway = 0, std::uint32_t* responder = nullptr) {
    online::UdpSock s;
    if (!s.open(0, ip == 0x7F000001u)) return false;
    const auto end = Clock::now() + std::chrono::milliseconds(timeout_ms);
    int wait = 250;
    while (Clock::now() < end) {
        if (aborted()) return false;
        s.send(ip, port, req);
        const auto next = std::min(end, Clock::now() + std::chrono::milliseconds(wait));
        while (Clock::now() < next) {
            std::uint32_t fi; std::uint16_t fp; std::string d;
            while (s.recv(&fi, &fp, &d))
                if (answers_from(ip, port, gateway, fi, fp) && accept(d, ctx)) {
                    *answer = d;
                    if (responder) *responder = fi;
                    return true;
                }
            if (aborted()) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        wait *= 2;
    }
    return false;
}

// ---- a minimal HTTP/1.1 client over TCP: one request, the whole answer (Connection: close), bounded
#ifdef _WIN32
using Fd = SOCKET;
constexpr Fd kBad = INVALID_SOCKET;
void close_fd(Fd f) { closesocket(f); }
#else
using Fd = int;
constexpr Fd kBad = -1;
void close_fd(Fd f) { ::close(f); }
#endif
bool wait_fd_once(Fd f, bool write, int ms) {
#ifdef _WIN32
    fd_set set;
    FD_ZERO(&set);
    FD_SET(f, &set);
    timeval tv{ms / 1000, (ms % 1000) * 1000};
    return select(0, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv) > 0;
#else
    pollfd p{f, static_cast<short>(write ? POLLOUT : POLLIN), 0};
    return ::poll(&p, 1, ms) > 0;
#endif
}
// (review: UPnP's description fetch and SOAP calls end with a stop too -- waited in 50 ms slices, the flag
//  read between them; a removal's calls run with it cleared, as the UDP ones)
bool wait_fd(Fd f, bool write, int ms) {
    for (;;) {
        if (aborted()) return false;
        const int slice = std::min(ms, 50);
        if (wait_fd_once(f, write, slice)) return true;
        ms -= slice;
        if (ms <= 0) return false;
    }
}
bool http(std::uint32_t ip, std::uint16_t port, const std::string& request, int timeout_ms, std::string* response) {
    { online::UdpSock warm; (void)warm; }   // (Windows: the socket library started, as UdpSock does)
    const Fd f = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (f == kBad) return false;
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(f, FIONBIO, &nb);
#else
    fcntl(f, F_SETFL, fcntl(f, F_GETFL, 0) | O_NONBLOCK);
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(ip);
#ifdef SO_NOSIGPIPE   // N1 (macOS): a send on a refused or reset connection gives EPIPE, not SIGPIPE (which ends the game)
    {
        int one = 1;
        setsockopt(f, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    }
#endif
    ::connect(f, reinterpret_cast<const sockaddr*>(&a), sizeof a);
    const auto end = Clock::now() + std::chrono::milliseconds(timeout_ms);
    auto left = [&] { return static_cast<int>(std::max<long long>(0, std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count())); };
    if (!wait_fd(f, true, left())) { close_fd(f); return false; }
    {   // N1: a refused connect also makes the socket writable: its error read first, nothing sent on it
        int err = 0;
        socklen_t len = sizeof err;
        if (getsockopt(f, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len) != 0 || err != 0) { close_fd(f); return false; }
    }
#ifdef MSG_NOSIGNAL
    constexpr int kSendFlags = MSG_NOSIGNAL;   // N1 (Linux): no SIGPIPE when the router drops the connection mid-send
#else
    constexpr int kSendFlags = 0;
#endif
    std::size_t sent = 0;
    while (sent < request.size()) {
        if (!wait_fd(f, true, left())) { close_fd(f); return false; }
        const auto n = ::send(f, request.data() + sent, static_cast<int>(request.size() - sent), kSendFlags);
        if (n <= 0) { close_fd(f); return false; }
        sent += static_cast<std::size_t>(n);
    }
    response->clear();
    char buf[4096];
    while (left() > 0) {
        if (!wait_fd(f, false, left())) break;
        const auto n = ::recv(f, buf, sizeof buf, 0);
        if (n <= 0) break;   // closed (Connection: close): the whole answer
        response->append(buf, static_cast<std::size_t>(n));
        if (response->size() > kMaxHttp) { close_fd(f); return false; }
    }
    close_fd(f);
    return response->compare(0, 9, "HTTP/1.1 ") == 0 || response->compare(0, 9, "HTTP/1.0 ") == 0;
}
int http_status(const std::string& r) { return r.size() >= 12 ? std::atoi(r.c_str() + 9) : 0; }
std::string http_body(const std::string& r) {
    const std::size_t at = r.find("\r\n\r\n");
    return at == std::string::npos ? "" : r.substr(at + 4);
}
std::string ip_text(std::uint32_t ip) {
    char b[20];
    std::snprintf(b, sizeof b, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
    return b;
}
bool parse_ip(const std::string& t, std::uint32_t* ip) {
    std::uint16_t p;
    return online::parse_endpoint(t, 1, ip, &p) && t.find(':') == std::string::npos;
}
}  // namespace

std::string xml_text(const std::string& xml, const std::string& name, std::size_t from) {
    const std::string open = "<" + name + ">", close = "</" + name + ">";
    std::size_t a = xml.find(open, from);
    if (a == std::string::npos) {   // a namespace prefix: <x:name>
        const std::size_t c = xml.find(":" + name + ">", from);
        if (c == std::string::npos) return "";
        a = xml.rfind('<', c);
        if (a == std::string::npos) return "";
        const std::size_t start = c + name.size() + 2;
        const std::size_t e = xml.find("</", start);
        return e == std::string::npos ? "" : xml.substr(start, e - start);
    }
    const std::size_t start = a + open.size(), e = xml.find(close, start);
    return e == std::string::npos ? "" : xml.substr(start, e - start);
}

bool parse_http_url(const std::string& url, std::uint32_t* ip, std::uint16_t* port, std::string* path) {
    if (url.compare(0, 7, "http://") != 0) return false;
    const std::size_t slash = url.find('/', 7);
    const std::string host = url.substr(7, slash == std::string::npos ? std::string::npos : slash - 7);
    if (!online::parse_endpoint(host, 80, ip, port)) return false;
    *path = slash == std::string::npos ? "/" : url.substr(slash);
    return true;
}

// ---- NAT-PMP (RFC 6886)
namespace {
bool natpmp_addr_answer(const std::string& d, const void*) { return d.size() >= 12 && d[0] == 0 && static_cast<unsigned char>(d[1]) == 128; }
bool natpmp_map_answer(const std::string& d, const void*) { return d.size() >= 16 && d[0] == 0 && static_cast<unsigned char>(d[1]) == 129; }
const char* natpmp_error(unsigned code) {
    switch (code) {
    case 1: return "The router does not support this version of NAT-PMP.";
    case 2: return "The router refused: port mapping is switched off in its settings.";
    case 3: return "The router has no connection to the internet.";
    case 4: return "The router has no free ports.";
    default: return "The router refused the port mapping.";
    }
}
}  // namespace
Result natpmp_map(std::uint32_t gw, std::uint16_t gp, const Request& r, int timeout_ms) {
    Result out;
    std::string ans;
    if (!udp_ask(gw, gp, std::string("\0\0", 2), timeout_ms, natpmp_addr_answer, nullptr, &ans)) { out.why = "No answer from the router (NAT-PMP)."; return out; }
    if (get16(ans, 2) != 0) { out.why = natpmp_error(get16(ans, 2)); return out; }
    out.external_ip = get32(ans, 8);
    std::string req("\0\1\0\0", 4);   // version 0, opcode 1 (UDP)
    put16(req, r.internal_port);
    put16(req, r.external_port ? r.external_port : r.internal_port);
    put32(req, r.lifetime_s);
    if (!udp_ask(gw, gp, req, timeout_ms, natpmp_map_answer, nullptr, &ans)) { out.why = "No answer from the router to the mapping (NAT-PMP)."; return out; }
    if (get16(ans, 2) != 0) { out.why = natpmp_error(get16(ans, 2)); return out; }
    if (get16(ans, 8) != r.internal_port) { out.why = "The router answered for another port (NAT-PMP)."; return out; }
    out.external_port = static_cast<std::uint16_t>(get16(ans, 10));
    out.lifetime_s = get32(ans, 12);
    out.ok = out.external_port != 0;
    if (!out.ok) out.why = "The router gave no external port (NAT-PMP).";
    return out;
}
bool natpmp_unmap(std::uint32_t gw, std::uint16_t gp, const Request& r, int timeout_ms) {
    std::string req("\0\1\0\0", 4);   // a lifetime of 0 removes the mapping
    put16(req, r.internal_port);
    put16(req, 0);
    put32(req, 0);
    std::string ans;
    return udp_ask(gw, gp, req, timeout_ms, natpmp_map_answer, nullptr, &ans) && get16(ans, 2) == 0;
}

// ---- PCP (RFC 6887), the MAP and ANNOUNCE opcodes
namespace {
struct PcpCtx { std::string nonce; };
// a MAP answer to this nonce, or (pcp) NAT-PMP's version-0 answer: a router that speaks NAT-PMP only says so at once
// (RFC 6887 9: UNSUPP_VERSION), rather than leaving the request to time out
bool pcp_answer(const std::string& d, const void* c) {
    const PcpCtx& p = *static_cast<const PcpCtx*>(c);
    if (d.size() >= 4 && d[0] == 0) return true;
    return d.size() >= 60 && d[0] == 2 && static_cast<unsigned char>(d[1]) == 0x81 && d.compare(24, 12, p.nonce) == 0;
}
bool pcp_announce_answer(const std::string& d, const void*) {
    return (d.size() >= 4 && d[0] == 0) || (d.size() >= 24 && d[0] == 2 && static_cast<unsigned char>(d[1]) == 0x80);
}
void put_v4mapped(std::string& s, std::uint32_t ip) { s += std::string(10, '\0'); s += "\xff\xff"; put32(s, ip); }
std::string pcp_nonce() {
    std::string n;
    std::mt19937_64 rng(std::random_device{}());
    for (int i = 0; i < 12; ++i) n += static_cast<char>(rng() & 255);
    return n;
}
std::string pcp_map_request(const Request& r, const std::string& nonce, std::uint32_t lifetime_s) {
    std::string req;
    req += static_cast<char>(2);      // version
    req += static_cast<char>(1);      // R = 0, opcode MAP
    put16(req, 0);
    put32(req, lifetime_s);
    put_v4mapped(req, r.internal_ip);
    req += nonce;
    req += static_cast<char>(17);     // UDP
    req += std::string(3, '\0');
    put16(req, r.internal_port);
    put16(req, lifetime_s ? (r.external_port ? r.external_port : r.internal_port) : 0);   // (a removal: 0, RFC 6887 15)
    put_v4mapped(req, 0);             // any external address
    return req;
}
}  // namespace
Result pcp_map(std::uint32_t gw, std::uint16_t gp, const Request& r, int timeout_ms, std::string* nonce) {
    Result out;
    PcpCtx ctx;
    ctx.nonce = nonce && nonce->size() == 12 ? *nonce : pcp_nonce();
    if (nonce) *nonce = ctx.nonce;
    std::string ans;
    if (!udp_ask(gw, gp, pcp_map_request(r, ctx.nonce, r.lifetime_s), timeout_ms, pcp_answer, &ctx, &ans)) {
        out.why = "No answer from the router (PCP).";
        return out;
    }
    if (ans[0] == 0) { out.why = "The router does not speak PCP (NAT-PMP only): unsupported."; return out; }
    const unsigned code = static_cast<unsigned char>(ans[3]);
    if (code != 0) { out.why = code == 2 ? "The router refused: port mapping is switched off in its settings." : "The router refused the port mapping (PCP)."; return out; }
    if (static_cast<unsigned char>(ans[36]) != 17 || get16(ans, 40) != r.internal_port) { out.why = "The router answered for another mapping (PCP)."; return out; }
    out.lifetime_s = get32(ans, 4);
    out.external_port = static_cast<std::uint16_t>(get16(ans, 42));
    if (ans.compare(44, 12, std::string(10, '\0') + "\xff\xff") == 0) out.external_ip = get32(ans, 56);
    out.ok = out.external_port != 0;
    if (!out.ok) out.why = "The router gave no external port (PCP).";
    return out;
}
bool pcp_unmap(std::uint32_t gw, std::uint16_t gp, const Request& r, const std::string& nonce, int timeout_ms) {
    if (nonce.size() != 12) return false;
    PcpCtx ctx{nonce};
    std::string ans;
    return udp_ask(gw, gp, pcp_map_request(r, nonce, 0), timeout_ms, pcp_answer, &ctx, &ans) && ans[0] == 2 && ans[3] == 0;
}

// ---- UPnP IGD
namespace {
bool ssdp_answer(const std::string& d, const void*) { return d.compare(0, 12, "HTTP/1.1 200") == 0; }
std::string header(const std::string& msg, const std::string& name) {   // a header's value, the name case-blind
    std::size_t at = 0;
    while ((at = msg.find("\r\n", at)) != std::string::npos) {
        at += 2;
        if (msg.size() - at < name.size() + 1) break;
        bool same = true;
        for (std::size_t i = 0; i < name.size() && same; ++i) same = (msg[at + i] | 0x20) == (name[i] | 0x20);
        if (same && msg[at + name.size()] == ':') {
            std::size_t v = at + name.size() + 1;
            while (v < msg.size() && msg[v] == ' ') ++v;
            return msg.substr(v, msg.find("\r\n", v) - v);
        }
    }
    return "";
}
std::string soap(const Upnp& u, const char* action, const std::string& args) {
    return "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
           "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + std::string(action) + " xmlns:u=\"" +
           u.service_type + "\">" + args + "</u:" + action + "></s:Body></s:Envelope>\r\n";
}
bool soap_call(const Upnp& u, const char* action, const std::string& args, int timeout_ms, std::string* body) {
    std::uint32_t ip; std::uint16_t port; std::string path;
    if (!parse_http_url(u.control_url, &ip, &port, &path)) return false;
    const std::string b = soap(u, action, args);
    const std::string req = "POST " + path + " HTTP/1.1\r\nHost: " + ip_text(ip) + ":" + std::to_string(port) +
                            "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + u.service_type + "#" + action +
                            "\"\r\nContent-Length: " + std::to_string(b.size()) + "\r\nConnection: close\r\n\r\n" + b;
    std::string resp;
    if (!http(ip, port, req, timeout_ms, &resp)) return false;
    *body = http_body(resp);
    return http_status(resp) == 200;
}
}  // namespace
bool upnp_discover(Upnp* u, int timeout_ms, std::string* why) {
    const std::string search = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n"
                               "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
    std::string ans;
    std::uint32_t responder = 0;
    if (!udp_ask(u->ssdp_ip, u->ssdp_port, search, timeout_ms, ssdp_answer, nullptr, &ans, u->gateway, &responder)) { if (why) *why = "No UPnP router answered."; return false; }
    const std::string loc = header(ans, "LOCATION");
    std::uint32_t ip; std::uint16_t port; std::string path;
    if (!parse_http_url(loc, &ip, &port, &path)) { if (why) *why = "The UPnP router gave no usable description address."; return false; }
    // (review: the description and the control address on the router that answered -- never another host)
    if (ip != responder) { if (why) *why = "The UPnP answer pointed to another address than the router's."; return false; }
    std::string resp;
    if (!http(ip, port, "GET " + path + " HTTP/1.1\r\nHost: " + ip_text(ip) + ":" + std::to_string(port) + "\r\nConnection: close\r\n\r\n", timeout_ms, &resp) ||
        http_status(resp) != 200) {
        if (why) *why = "The UPnP router's description could not be read.";
        return false;
    }
    const std::string xml = http_body(resp);
    for (const char* type : {"urn:schemas-upnp-org:service:WANIPConnection:2", "urn:schemas-upnp-org:service:WANIPConnection:1",
                             "urn:schemas-upnp-org:service:WANPPPConnection:1"}) {
        const std::size_t at = xml.find(std::string("<serviceType>") + type + "</serviceType>");
        if (at == std::string::npos) continue;
        std::string ctl = xml_text(xml, "controlURL", at);
        if (ctl.empty()) continue;
        if (ctl.compare(0, 7, "http://") != 0) ctl = "http://" + ip_text(ip) + ":" + std::to_string(port) + (ctl[0] == '/' ? "" : "/") + ctl;
        std::uint32_t cip; std::uint16_t cport; std::string cpath;
        if (!parse_http_url(ctl, &cip, &cport, &cpath) || cip != responder) continue;
        u->control_url = ctl;
        u->service_type = type;
        return true;
    }
    if (why) *why = "The UPnP router has no internet connection service.";
    return false;
}
Result upnp_map(const Upnp& u, const Request& r, int timeout_ms) {
    Result out;
    std::string body;
    if (soap_call(u, "GetExternalIPAddress", "", timeout_ms, &body)) parse_ip(xml_text(body, "NewExternalIPAddress"), &out.external_ip);
    const unsigned ext = r.external_port ? r.external_port : r.internal_port;
    const std::string args = "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(ext) +
                             "</NewExternalPort><NewProtocol>UDP</NewProtocol><NewInternalPort>" + std::to_string(r.internal_port) +
                             "</NewInternalPort><NewInternalClient>" + ip_text(r.internal_ip) +
                             "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>" + r.description +
                             "</NewPortMappingDescription><NewLeaseDuration>" + std::to_string(r.lifetime_s) + "</NewLeaseDuration>";
    if (!soap_call(u, "AddPortMapping", args, timeout_ms, &body)) {
        // (review: error 725, OnlyPermanentLeasesSupported -- asked again with lease 0, removed on stop as before)
        const std::string permanent = args.substr(0, args.find("<NewLeaseDuration>")) + "<NewLeaseDuration>0</NewLeaseDuration>";
        if (body.find("<errorCode>725</errorCode>") == std::string::npos || !soap_call(u, "AddPortMapping", permanent, timeout_ms, &body)) {
            out.why = "The UPnP router refused the port mapping.";
            return out;
        }
    }
    out.ok = true;
    out.external_port = static_cast<std::uint16_t>(ext);
    out.lifetime_s = r.lifetime_s;
    return out;
}
bool upnp_unmap(const Upnp& u, const Request& r, int timeout_ms) {
    std::string body;
    const unsigned ext = r.external_port ? r.external_port : r.internal_port;
    return soap_call(u, "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(ext) +
                                                 "</NewExternalPort><NewProtocol>UDP</NewProtocol>", timeout_ms, &body);
}

bool upnp_has_mapping(const Upnp& u, const Request& r, int timeout_ms) {
    std::string body;
    const unsigned ext = r.external_port ? r.external_port : r.internal_port;
    return soap_call(u, "GetSpecificPortMappingEntry", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(ext) +
                                                           "</NewExternalPort><NewProtocol>UDP</NewProtocol>", timeout_ms, &body) &&
           body.find("NewInternalClient") != std::string::npos;
}

std::uint32_t default_gateway(std::uint32_t lan_ip) {
    const std::uint32_t gw = route_gateway();
    return gw ? gw : lan_ip ? (lan_ip & 0xFFFFFF00u) | 1u : 0;
}
// R7 (Mac): Darwin's routing dump -- sysctl {CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, RTF_GATEWAY} -- is a list of
// struct rt_msghdr, each followed by its addresses (RTA_ bit order: the destination, the gateway, the netmask ...), each
// sockaddr rounded up to 4 bytes (Darwin's ROUNDUP over uint32_t; a length of 0 takes 4). The layout's numbers below are
// Darwin's, checked by static_assert where it is built (route_gateway); the parser itself runs anywhere (unit test on a
// recorded buffer). The default route's gateway, or 0 (then the caller guesses as before).
namespace darwin_route {
constexpr std::size_t kHdrSize = 92;   // sizeof(struct rt_msghdr): msglen u16, version u8, type u8, index u16 (+2), flags, addrs,
                                       // pid, seq, errno, use, inits (ints), then struct rt_metrics (14 x 4 bytes)
constexpr std::size_t kFlagsAt = 8, kAddrsAt = 12;
constexpr int kRtfGateway = 0x2, kRtaDst = 0x1, kRtaGateway = 0x2, kRtaNetmask = 0x4;
constexpr int kAfInet = 2;
constexpr std::size_t round_up(std::size_t len) { return len > 0 ? 1 + ((len - 1) | 3) : 4; }
}  // namespace darwin_route

std::uint32_t parse_route_dump(const std::uint8_t* p, std::size_t n) {
    using namespace darwin_route;
    auto addr_of = [&](std::size_t at) {   // a sockaddr_in's address (network order), from at + 4
        return std::uint32_t(p[at + 4]) << 24 | std::uint32_t(p[at + 5]) << 16 | std::uint32_t(p[at + 6]) << 8 | p[at + 7];
    };
    for (std::size_t at = 0; at + kHdrSize <= n;) {
        std::uint16_t len = 0;
        std::int32_t flags = 0, addrs = 0;
        std::memcpy(&len, p + at, 2);
        std::memcpy(&flags, p + at + kFlagsAt, 4);
        std::memcpy(&addrs, p + at + kAddrsAt, 4);
        if (len < kHdrSize || at + len > n) return 0;   // (a cut or foreign buffer: nothing trusted)
        const std::size_t end = at + len;
        if ((flags & kRtfGateway) && (addrs & kRtaDst) && (addrs & kRtaGateway)) {
            std::size_t sa = at + kHdrSize;
            if (sa + 2 > end) { at = end; continue; }   // (review: no address bytes in the message: nothing read past it)
            const std::size_t dlen = p[sa];
            const bool dst_any = dlen == 0 || (dlen >= 8 && sa + 8 <= end && p[sa + 1] == kAfInet && addr_of(sa) == 0);
            sa += round_up(dlen);
            if (dst_any && sa + 8 <= end && p[sa] >= 8 && p[sa + 1] == kAfInet) {
                const std::uint32_t gw = addr_of(sa);
                bool mask_any = true;   // (the default route's netmask, when given, is 0)
                if (addrs & kRtaNetmask) {
                    const std::size_t m = sa + round_up(p[sa]);
                    if (m < end && p[m] > 0)
                        for (std::size_t k = m + 4; k < std::min<std::size_t>(m + p[m], end) && k < m + 8; ++k) mask_any = mask_any && p[k] == 0;
                }
                if (mask_any && gw) return gw;
            }
        }
        at = end;
    }
    return 0;
}

std::uint32_t route_gateway() {
#ifdef _WIN32
    MIB_IPFORWARDROW row{};
    if (GetBestRoute(htonl(0x08080808u), 0, &row) == NO_ERROR && row.dwForwardNextHop) return ntohl(row.dwForwardNextHop);
#elif defined(__APPLE__) && !TARGET_OS_IPHONE
    static_assert(sizeof(struct rt_msghdr) == darwin_route::kHdrSize, "rt_msghdr's size");
    static_assert(offsetof(struct rt_msghdr, rtm_flags) == darwin_route::kFlagsAt && offsetof(struct rt_msghdr, rtm_addrs) == darwin_route::kAddrsAt,
                  "rt_msghdr's layout");
    static_assert(RTF_GATEWAY == darwin_route::kRtfGateway && RTA_DST == darwin_route::kRtaDst && RTA_GATEWAY == darwin_route::kRtaGateway &&
                  RTA_NETMASK == darwin_route::kRtaNetmask && AF_INET == darwin_route::kAfInet, "route constants");
    int mib[6] = {CTL_NET, PF_ROUTE, 0, AF_INET, NET_RT_FLAGS, RTF_GATEWAY};
    std::size_t len = 0;
    if (sysctl(mib, 6, nullptr, &len, nullptr, 0) == 0 && len > 0 && len < (std::size_t(1) << 22)) {
        std::vector<std::uint8_t> buf(len + 4096);   // (a route added between the two calls)
        len = buf.size();
        if (sysctl(mib, 6, buf.data(), &len, nullptr, 0) == 0)
            if (const std::uint32_t gw = parse_route_dump(buf.data(), std::min(len, buf.size()))) return gw;
    }
#else
    if (std::FILE* f = std::fopen("/proc/net/route", "r")) {
        char line[256];
        std::uint32_t gw = 0;
        while (std::fgets(line, sizeof line, f)) {
            char ifn[64];
            unsigned dest = 0, g = 0, flags = 0;
            if (std::sscanf(line, "%63s %x %x %x", ifn, &dest, &g, &flags) == 4 && dest == 0 && g && (flags & 2)) { gw = ntohl(g); break; }
        }
        std::fclose(f);
        if (gw) return gw;
    }
#endif
    return 0;
}

const char* proto_name(int proto) { return proto == 1 ? "NAT-PMP" : proto == 2 ? "PCP" : proto == 3 ? "UPnP" : "none"; }

Opened open_ports(std::uint32_t lan_ip, const std::vector<std::uint16_t>& ports, std::uint32_t lifetime_s, int timeout_ms, std::uint32_t gateway,
                  const Upnp* upnp_where, std::uint16_t natpmp_port, const std::atomic<bool>* abort) {
    struct Scope { const std::atomic<bool>* was = t_abort; explicit Scope(const std::atomic<bool>* a) { t_abort = a; } ~Scope() { t_abort = was; } } scope(abort);
    Opened o;
    o.gateway = gateway ? gateway : default_gateway(lan_ip);
    o.natpmp_port = natpmp_port;
    for (std::uint16_t p : ports) {
        Request r;
        r.internal_ip = lan_ip;
        r.internal_port = p;
        r.external_port = p;
        r.lifetime_s = lifetime_s;
        o.reqs.push_back(r);
    }
    // PCP first (pcp, 2026-12-14): each mapping's nonce kept for its renewal and removal
    {
        std::vector<std::string> nonces;
        bool ok = true;
        std::uint32_t ext = 0, life = lifetime_s;
        for (const Request& r : o.reqs) {
            std::string nonce;
            const Result res = pcp_map(o.gateway, o.natpmp_port, r, timeout_ms, &nonce);
            if (!res.ok || res.external_port != r.internal_port) {
                if (res.ok) { NoAbort na; pcp_unmap(o.gateway, o.natpmp_port, r, nonce, timeout_ms); }   // (made, but elsewhere: removed too)
                ok = false;
                o.why += std::string("PCP: ") + (res.ok ? "the router gave another port outside. " : res.why + " ");
                break;
            }
            nonces.push_back(nonce);
            if (res.external_ip) ext = res.external_ip;
            if (res.lifetime_s) life = std::min(life, res.lifetime_s);
        }
        if (ok) {
            o.proto = 2;
            o.pcp_nonce = nonces;
            o.external_ip = ext;
            o.lifetime_s = life;
            o.why.clear();
            return o;
        }
        {
            NoAbort na;
            for (std::size_t i = 0; i < nonces.size(); ++i) pcp_unmap(o.gateway, o.natpmp_port, o.reqs[i], nonces[i], timeout_ms);
        }
    }
    if (aborted()) { o.why += "stopped. "; return o; }
    // NAT-PMP
    {
        std::vector<Request> done;
        bool ok = true;
        std::uint32_t ext = 0, life = lifetime_s;
        for (const Request& r : o.reqs) {
            const Result res = natpmp_map(o.gateway, o.natpmp_port, r, timeout_ms);
            if (!res.ok || res.external_port != r.internal_port) {
                if (res.ok) { NoAbort na; natpmp_unmap(o.gateway, o.natpmp_port, r, timeout_ms); }   // (made, but elsewhere: removed too)
                ok = false;
                o.why += std::string("NAT-PMP: ") + (res.ok ? "the router gave another port outside. " : res.why + " ");
                break;
            }
            done.push_back(r);
            if (res.external_ip) ext = res.external_ip;
            if (res.lifetime_s) life = std::min(life, res.lifetime_s);
        }
        if (ok) {
            o.proto = 1;
            o.external_ip = ext;
            o.lifetime_s = life;
            o.why.clear();
            return o;
        }
        {
            NoAbort na;
            for (const Request& r : done) natpmp_unmap(o.gateway, o.natpmp_port, r, timeout_ms);
        }
        if (!done.empty() && o.why.empty()) o.why = "NAT-PMP: a port failed. ";
    }
    if (aborted()) { o.why += "stopped. "; return o; }
    // UPnP IGD
    {
        Upnp u = upnp_where ? *upnp_where : Upnp{};
        // (the multicast search's answer: the gateway's -- R7: a known one only; a guessed .1 (no route table read: a Mac)
        // would throw away a router at another address, so then any responder's answer is taken)
        if (!u.gateway) u.gateway = gateway ? gateway : route_gateway();
        std::string why;
        if (!upnp_discover(&u, timeout_ms, &why)) {
            o.why += "UPnP: " + why;
            return o;
        }
        std::vector<Request> done;
        bool ok = true;
        std::uint32_t ext = 0;
        for (const Request& r : o.reqs) {
            if (aborted()) { ok = false; o.why += "stopped. "; break; }
            const Result res = upnp_map(u, r, timeout_ms);
            if (!res.ok) { ok = false; o.why += "UPnP: " + res.why; break; }
            done.push_back(r);
            if (res.external_ip) ext = res.external_ip;
        }
        if (ok) {
            o.proto = 3;
            o.upnp = u;
            o.external_ip = ext;
            o.lifetime_s = lifetime_s;
            o.why.clear();
            return o;
        }
        NoAbort na;
        for (const Request& r : done) upnp_unmap(u, r, timeout_ms);
    }
    return o;
}

bool refresh_ports(Opened& o, int timeout_ms) {
    bool ok = o.proto != 0;
    for (std::size_t i = 0; i < o.reqs.size(); ++i) {
        const Request& r = o.reqs[i];
        if (o.proto == 1) ok &= natpmp_map(o.gateway, o.natpmp_port, r, timeout_ms).ok;
        else if (o.proto == 2 && i < o.pcp_nonce.size()) ok &= pcp_map(o.gateway, o.natpmp_port, r, timeout_ms, &o.pcp_nonce[i]).ok;   // (its nonce)
        else if (o.proto == 3) ok &= upnp_map(o.upnp, r, timeout_ms).ok;
    }
    return ok;
}

void close_ports(Opened& o, int timeout_ms) {
    for (std::size_t i = 0; i < o.reqs.size(); ++i) {
        const Request& r = o.reqs[i];
        if (o.proto == 1) natpmp_unmap(o.gateway, o.natpmp_port, r, timeout_ms);
        else if (o.proto == 2 && i < o.pcp_nonce.size()) pcp_unmap(o.gateway, o.natpmp_port, r, o.pcp_nonce[i], timeout_ms);
        else if (o.proto == 3) upnp_unmap(o.upnp, r, timeout_ms);
    }
    o.proto = 0;
    o.pcp_nonce.clear();
}

Probe probe_router(std::uint32_t lan_ip, int timeout_ms, std::uint32_t gateway, const Upnp* upnp_where, std::uint16_t natpmp_port) {
    Probe pr;
    pr.gateway = gateway ? gateway : default_gateway(lan_ip);
    // PCP's ANNOUNCE (RFC 6887 14.1): version 2, opcode 0, lifetime 0, this computer's address: the server's state, nothing made
    {
        std::string req;
        req += static_cast<char>(2);
        req += static_cast<char>(0);
        put16(req, 0);
        put32(req, 0);
        put_v4mapped(req, lan_ip);
        std::string ans;
        if (udp_ask(pr.gateway, natpmp_port, req, timeout_ms, pcp_announce_answer, nullptr, &ans) && ans[0] == 2) {
            if (ans[3] == 0) { pr.proto = 2; return pr; }
            pr.why += "PCP: the router answered with result " + std::to_string(static_cast<unsigned char>(ans[3])) + ". ";
        } else {
            pr.why += "PCP: no answer. ";
        }
    }
    // NAT-PMP's external address (opcode 0): nothing made
    {
        std::string ans;
        if (udp_ask(pr.gateway, natpmp_port, std::string("\0\0", 2), timeout_ms, natpmp_addr_answer, nullptr, &ans)) {
            if (get16(ans, 2) == 0) { pr.proto = 1; pr.external_ip = get32(ans, 8); pr.why.clear(); return pr; }
            pr.why += std::string("NAT-PMP: ") + natpmp_error(get16(ans, 2)) + " ";
        } else {
            pr.why += "NAT-PMP: no answer. ";
        }
    }
    // UPnP IGD: found, and its external address (nothing made)
    {
        Upnp u = upnp_where ? *upnp_where : Upnp{};
        if (!u.gateway) u.gateway = gateway ? gateway : route_gateway();   // (R7: as open_ports)
        std::string why, body;
        if (!upnp_discover(&u, timeout_ms, &why)) { pr.why += "UPnP: " + why; return pr; }
        pr.proto = 3;
        if (soap_call(u, "GetExternalIPAddress", "", timeout_ms, &body)) parse_ip(xml_text(body, "NewExternalIPAddress"), &pr.external_ip);
        pr.why.clear();
    }
    return pr;
}

void HostMapping::start(std::uint32_t lan_ip, std::vector<std::uint16_t> ports, std::uint32_t lifetime_s, std::function<void(const std::string&)> log,
                        std::uint32_t gateway, std::uint16_t natpmp_port, const Upnp* upnp_where) {
    if (t_.joinable()) return;
    if (closing_.joinable()) closing_.join();   // (the last mapping's ports closed first: it reads the flags below)
    stop_ = false;   // (started again after a stop: hosting again)
    ended_ = false;
    remove_ = true;
    const Upnp where = upnp_where ? *upnp_where : Upnp{};
    const bool has_where = upnp_where != nullptr;
    t_ = std::thread([this, lan_ip, ports, lifetime_s, log, gateway, natpmp_port, where, has_where] {
        Opened o = open_ports(lan_ip, ports, lifetime_s, 2000, gateway, has_where ? &where : nullptr, natpmp_port, &stop_);
        std::string list;
        for (std::uint16_t p : ports) list += (list.empty() ? "" : ", ") + std::to_string(p);
        if (o.proto) {
            char ext[32];
            std::snprintf(ext, sizeof ext, "%u.%u.%u.%u", o.external_ip >> 24, o.external_ip >> 16 & 255, o.external_ip >> 8 & 255, o.external_ip & 255);
            log(std::string("router: UDP ") + list + " opened with " + proto_name(o.proto) + " for " + std::to_string(o.lifetime_s) + " s (outside: " +
                (o.external_ip ? ext : "the router did not say") + ")");
        } else {
            log("router: UDP " + list + " not opened: " + o.why);
        }
        std::unique_lock<std::mutex> lk(m_);
        while (o.proto && !stop_) {
            const auto wait = std::chrono::seconds(std::max<std::uint32_t>(60, o.lifetime_s / 2));
            if (cv_.wait_for(lk, wait, [this] { return stop_.load(); })) break;
            lk.unlock();
            log(refresh_ports(o, 2000) ? "router: the ports' lease renewed" : "router: the lease could not be renewed");
            lk.lock();
        }
        lk.unlock();
        if (o.proto && remove_) {
            close_ports(o, 1500);
            log("router: UDP " + list + " closed again");
        } else if (o.proto) {
            log("router: UDP " + list + " left to expire (the network changed)");
        }
        ended_ = true;
    });
}

bool HostMapping::stop_and_wait(int ms) {
    stop(true);
    for (int waited = 0; !ended_ && waited < ms; waited += 10) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return ended_;
}

void HostMapping::stop(bool remove) {
    {
        std::lock_guard<std::mutex> lk(m_);
        remove_ = remove;
        stop_ = true;
    }
    cv_.notify_all();
    if (!t_.joinable()) return;
    if (closing_.joinable()) closing_.join();
    closing_ = std::move(t_);   // (it ends by itself: its ports closed, or left to expire)
}

}  // namespace b3native::portmap
