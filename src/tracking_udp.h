#pragma once
// Winsock headers must precede windows.h in the translation unit.
// ws2_32.dll is loaded lazily only when head tracking is enabled so ExanimaFirstPerson.dll has zero static network imports.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <atomic>
#include "tracking.h"

namespace fp {
struct WinsockApi {
    int(WSAAPI* startup)(WORD, LPWSADATA) = nullptr;
    int(WSAAPI* cleanup)() = nullptr;
    int(WSAAPI* lastError)() = nullptr;
    SOCKET(WSAAPI* openSocket)(int, int, int) = nullptr;
    int(WSAAPI* closeSocket)(SOCKET) = nullptr;
    int(WSAAPI* setSockOpt)(SOCKET, int, int, const char*, int) = nullptr;
    int(WSAAPI* bindSocket)(SOCKET, const sockaddr*, int) = nullptr;
    int(WSAAPI* ioctlSocket)(SOCKET, long, u_long*) = nullptr;
    int(WSAAPI* getSockName)(SOCKET, sockaddr*, int*) = nullptr;
    int(WSAAPI* recvFrom)(SOCKET, char*, int, int, sockaddr*, int*) = nullptr;
    WSAEVENT(WSAAPI* createEvent)() = nullptr;
    BOOL(WSAAPI* closeEvent)(WSAEVENT) = nullptr;
    int(WSAAPI* eventSelect)(SOCKET, WSAEVENT, long) = nullptr;
    BOOL(WSAAPI* setEvent)(WSAEVENT) = nullptr;
    BOOL(WSAAPI* resetEvent)(WSAEVENT) = nullptr;
    bool ready = false;
};

inline const WinsockApi& loadWinsock() {
    static const WinsockApi api = [] {
        WinsockApi a{};
        const HMODULE mod = LoadLibraryW(L"ws2_32.dll");
        if (!mod) return a;
        auto sym = [&](auto& fn, const char* name) {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(mod, name)));
            return fn != nullptr;
        };
        a.ready = sym(a.startup, "WSAStartup") && sym(a.cleanup, "WSACleanup") &&
                  sym(a.lastError, "WSAGetLastError") && sym(a.openSocket, "socket") &&
                  sym(a.closeSocket, "closesocket") && sym(a.setSockOpt, "setsockopt") &&
                  sym(a.bindSocket, "bind") && sym(a.ioctlSocket, "ioctlsocket") &&
                  sym(a.getSockName, "getsockname") && sym(a.recvFrom, "recvfrom") &&
                  sym(a.createEvent, "WSACreateEvent") && sym(a.closeEvent, "WSACloseEvent") &&
                  sym(a.eventSelect, "WSAEventSelect") && sym(a.setEvent, "WSASetEvent") &&
                  sym(a.resetEvent, "WSAResetEvent");
        return a;
    }();
    return api;
}

class TrackingUdp {
public:
    enum class Status { off, waiting, receiving, unavailable };
    explicit TrackingUdp(unsigned port = trackingPort) : requestedPort(port) {}
    TrackingUdp(const TrackingUdp&) = delete;
    TrackingUdp& operator=(const TrackingUdp&) = delete;
    // Called only by the existing session worker, outside all game-state locks.
    void service(bool enabled) {
        if (!enabled) { stop(); return; }
        const unsigned wantedPort = requestedPort.load(std::memory_order_relaxed);
        if (worker && boundPort.load(std::memory_order_relaxed) != 0 &&
            boundPort.load(std::memory_order_relaxed) != wantedPort)
            stop();
        const ULONGLONG now = GetTickCount64();
        if (worker) {
            const DWORD result = WaitForSingleObject(worker, 0);
            if (result == WAIT_TIMEOUT) return;
            if (result != WAIT_OBJECT_0) {
                // Never replace or close a worker whose completion is uncertain.
                state = Status::unavailable;
                return;
            }
            CloseHandle(worker);
            CloseHandle(wake);
            worker = wake = nullptr;
            clearSample();
            boundPort = 0;
            state = Status::unavailable;
            if (bindRefused.exchange(false) && !bindNoticeGiven) bindNoticeGiven = bindNoticeDue = true;
            retry.failed(now, listened.exchange(false));
        }
        if (retry.waiting(now)) return;
        clearSample();
        state = Status::waiting;
        wake = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (wake) worker = CreateThread(nullptr, 0, entry, this, 0, nullptr);
        if (!worker) {
            if (wake) CloseHandle(wake);
            wake = nullptr;
            state = Status::unavailable;
            retry.failed(now, false);
        }
    }
    // Session worker only. True once per switch-on when the port could not be bound, so the
    // caller can tell the player; switching tracking off and on again re-arms it.
    bool takeBindNotice() {
        const bool due = bindNoticeDue;
        bindNoticeDue = false;
        return due;
    }
    void setPort(unsigned port) noexcept {
        const unsigned clamped = port < 1024u ? 1024u : (port > 65535u ? 65535u : port);
        requestedPort.store(clamped, std::memory_order_relaxed);
    }
    unsigned listenPort() const { return requestedPort.load(std::memory_order_relaxed); }
    void stop() {
        retry.reset();
        bindNoticeGiven = bindNoticeDue = false;
        if (worker) {
            SetEvent(wake);
            // Ordinary polling work is bounded; OS call latency is not guaranteed.
            if (WaitForSingleObject(worker, INFINITE) != WAIT_OBJECT_0) {
                state = Status::unavailable;
                return; // retain ownership rather than close a possibly live worker
            }
            CloseHandle(worker);
            CloseHandle(wake);
            worker = wake = nullptr;
            listened = bindRefused = false;
        }
        clearSample();
        boundPort = 0;
        state = Status::off;
    }
    TrackingSample snapshot() {
        AcquireSRWLockShared(&lock);
        const auto copy = latest;
        ReleaseSRWLockShared(&lock);
        return copy;
    }
    Status status() const { return state.load(); }
    unsigned port() const { return boundPort.load(); }
private:
    HANDLE worker = nullptr, wake = nullptr;
    SRWLOCK lock = SRWLOCK_INIT;
    TrackingSample latest;
    std::atomic<Status> state{Status::off};
    std::atomic<unsigned> generation{0}; // written by successive receiver threads
    // Set by the receiver thread, taken by the session worker when it reaps that thread.
    std::atomic<bool> listened{false}, bindRefused{false};
    // Session worker only, like worker/wake ownership.
    TrackingRetry retry;
    bool bindNoticeGiven = false, bindNoticeDue = false;
    void clearSample() {
        AcquireSRWLockExclusive(&lock);
        latest = {};
        ReleaseSRWLockExclusive(&lock);
    }
    std::atomic<unsigned> requestedPort;
    std::atomic<unsigned> boundPort{0};
    static constexpr u_short swap16(u_short v) noexcept { return u_short((v << 8) | (v >> 8)); }
    static DWORD WINAPI entry(void* p) { return static_cast<TrackingUdp*>(p)->receive(); }
    DWORD receive() {
        state = Status::waiting;
        const WinsockApi& ws = loadWinsock();
        WSADATA data{};
        if (!ws.ready || ws.startup(MAKEWORD(2, 2), &data)) { state = Status::unavailable; return 1; }
        SOCKET socketHandle = ws.openSocket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        WSAEVENT sockEvent = ws.createEvent();
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = 0x0100007Fu; // 127.0.0.1 in network byte order
        address.sin_port = swap16(u_short(requestedPort.load(std::memory_order_relaxed)));
        BOOL exclusive = TRUE;
        u_long nonblocking = 1;
        bool ready = socketHandle != INVALID_SOCKET &&
            sockEvent != WSA_INVALID_EVENT &&
            !ws.setSockOpt(socketHandle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                           reinterpret_cast<const char*>(&exclusive), sizeof exclusive);
        if (ready && ws.bindSocket(socketHandle, reinterpret_cast<const sockaddr*>(&address), sizeof address)) {
            const int error = ws.lastError();
            // In use, or held exclusively by another program; other errors are not the port's.
            if (error == WSAEADDRINUSE || error == WSAEACCES) bindRefused = true;
            ready = false;
        }
        ready = ready && !ws.ioctlSocket(socketHandle, FIONBIO, &nonblocking) &&
                !ws.eventSelect(socketHandle, sockEvent, FD_READ | FD_CLOSE);
        if (!ready) {
            if (sockEvent != WSA_INVALID_EVENT) ws.closeEvent(sockEvent);
            if (socketHandle != INVALID_SOCKET) ws.closeSocket(socketHandle);
            ws.cleanup();
            state = Status::unavailable;
            return 1;
        }
        listened = true;
        unsigned connection = ++generation;
        int addressSize = sizeof address;
        if (!ws.getSockName(socketHandle, reinterpret_cast<sockaddr*>(&address), &addressSize))
            boundPort = swap16(address.sin_port);
        uint64_t sequence = 0;
        sockaddr_in acceptedSender{};
        ULONGLONG lastAccepted = 0;
        bool haveSender = false;
        bool receiveFailed = false;
        ws.setEvent(sockEvent); // Drain anything queued between bind() and WSAEventSelect().
        const HANDLE events[2] = {wake, sockEvent}; // wake at index 0 guarantees stop() priority under flood.
        while (!receiveFailed) {
            const DWORD waited = WaitForMultipleObjects(2, events, FALSE, INFINITE);
            if (waited == WAIT_OBJECT_0) break;
            if (waited != WAIT_OBJECT_0 + 1) {
                receiveFailed = true;
                clearSample();
                state = Status::unavailable;
                break;
            }
            ws.resetEvent(sockEvent);
            bool drained = false;
            // Bounded work even if a sender floods the endpoint; shutdown always gets a turn.
            for (unsigned i = 0; i < 64; ++i) {
                char bytes[49]; // oversized packets must never masquerade as a six-double packet
                sockaddr_in sender{};
                int senderSize = sizeof sender;
                const int n = ws.recvFrom(socketHandle, bytes, sizeof bytes, 0,
                                          reinterpret_cast<sockaddr*>(&sender), &senderSize);
                if (n == SOCKET_ERROR) {
                    const int error = ws.lastError();
                    if (error == WSAEMSGSIZE) continue;
                    // Empty queues and interrupted calls retry on the next socket event.
                    if (error == WSAEWOULDBLOCK || error == WSAEINTR) {
                        drained = true;
                        break;
                    }
                    // Do not leave a broken receiver alive: service() can only reap
                    // and back off/restart a completed worker. Retire its pose now.
                    receiveFailed = true;
                    clearSample();
                    state = Status::unavailable;
                    break;
                }
                TrackingSample sample;
                if (!decodeTracking(bytes, size_t(n), sample.rotation)) continue;
                const ULONGLONG now = GetTickCount64();
                const bool continuous = haveSender && now >= lastAccepted &&
                                        now - lastAccepted <= trackingStaleMs;
                const bool sameSender = haveSender && sender.sin_addr.s_addr == acceptedSender.sin_addr.s_addr &&
                                        sender.sin_port == acceptedSender.sin_port;
                // Two local tracking applications must not alternate the camera pose.
                // A fresh connection owns the stream until it goes stale.
                if (continuous && !sameSender) continue;
                if (haveSender && !continuous) ++connection;
                generation = connection;
                acceptedSender = sender;
                haveSender = true;
                lastAccepted = now;
                sample.valid = true;
                sample.generation = connection;
                sample.sequence = ++sequence;
                sample.received = now;
                AcquireSRWLockExclusive(&lock);
                latest = sample;
                ReleaseSRWLockExclusive(&lock);
                state = Status::receiving;
            }
            if (!drained && !receiveFailed) ws.setEvent(sockEvent);
        }
        ws.closeEvent(sockEvent);
        ws.closeSocket(socketHandle);
        boundPort = 0;
        ws.cleanup();
        return receiveFailed ? 1 : 0;
    }
};
} // namespace fp
