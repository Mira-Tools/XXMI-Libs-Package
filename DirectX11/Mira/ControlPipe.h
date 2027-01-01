#pragma once

// The named pipe of the control channel: one local client at a time, one
// message per request and reply. Adapted from EFMR, src/control/pipe.{h,cpp}
// (MIT License, Copyright (c) 2026 QAQ-Revival). Unlike there, nobody waits on
// a thread of its own: the process's thread pool runs a session while a client
// is connected, and without one there is only the pipe itself.

#include "ControlProtocol.h"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace Mira::Control {

// The text of a reply, or how to make it from what the frame thread has put
// together. The session does that on its own thread, as formatting a long one
// takes longer than looking up what is in it.
class Reply {
	std::string text;
	std::function<std::string()> make;
public:
	Reply(std::string text = {}) : text(std::move(text)) {}
	Reply(std::function<std::string()> make) : make(std::move(make)) {}
	// Once:
	std::string take() { return make ? make() : std::move(text); }
};

// One request handed to the frame thread. The session waits for its reply.
struct Exchange {
	enum class State : uint8_t { Queued, Running, Done, Abandoned };
	Request request;
	Reply reply;
	State state = State::Queued;
};

struct Timeouts {
	DWORD idle = 30000;    // a connected client sends nothing
	DWORD reply = 10000;   // the frame thread has not answered
	DWORD reload = 120000; // a reload has not settled
	DWORD write = 5000;    // the client does not read its reply
};

class Server {
public:
	// The reply timeout of a command that another module added, zero for any other word.
	using CustomTimeout = std::function<DWORD(std::string_view)>;

	Server() = default;
	Server(const Server &) = delete;
	Server &operator=(const Server &) = delete;
	~Server() { stop(); }

	// Creates the pipe and starts to listen. Returns zero or the Win32 error,
	// ERROR_ACCESS_DENIED or ERROR_PIPE_BUSY if the name is taken.
	DWORD start(const std::wstring &name, std::string version, CustomTimeout custom = {}, Timeouts timeouts = {});
	// Waits for a session under way, which ends at once. Not from DllMain.
	void stop();
	bool running() const { return pipe != INVALID_HANDLE_VALUE; }

	// \\.\pipe\XXMI.Control.<process id>
	static std::wstring default_name();
	// Who may connect, as SDDL. Empty when the process token cannot be read.
	static std::wstring access();

	// Frame thread. A single relaxed load while no request waits.
	bool waiting() const { return queued.load(std::memory_order_relaxed); }
	std::vector<std::shared_ptr<Exchange>> take();
	// False if the session has given up on the request.
	bool begin(Exchange &exchange);
	bool abandoned(const Exchange &exchange) const;
	void complete(Exchange &exchange, Reply reply);
	void publish(const Status &status);
	void set_features(std::vector<std::string> features);
	Status status() const;

private:
	enum class Got { Message, TooLong, Closed };
	static void CALLBACK connected(PTP_CALLBACK_INSTANCE instance, void *self, void *overlapped, ULONG result, ULONG_PTR, PTP_IO);
	static void CALLBACK submitted(PTP_CALLBACK_INSTANCE instance, void *self, PTP_WORK);
	void listen();
	void session(bool client);
	bool wait(OVERLAPPED &overlapped, DWORD timeout);
	Got read(std::string &message);
	bool write(const std::string &reply);
	std::string handle(std::string_view message);

	HANDLE pipe = INVALID_HANDLE_VALUE, transfer{}, quit{};
	PTP_IO connects{};
	PTP_WORK sessions{};
	OVERLAPPED connecting{};
	std::atomic<bool> queued{};
	mutable std::mutex lock;
	std::condition_variable changed;
	std::vector<std::shared_ptr<Exchange>> queue;
	Status current;
	std::vector<std::string> features;
	std::string build;
	CustomTimeout custom;
	Timeouts limits;
	bool stopping{};
};

}
