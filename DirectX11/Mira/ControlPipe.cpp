// Adapted from EFMR, src/control/pipe.cpp (MIT License, Copyright (c) 2026 QAQ-Revival).

#include "ControlPipe.h"

#include <sddl.h>

#include <array>
#include <chrono>

#pragma comment(lib, "advapi32.lib")

namespace Mira::Control {
namespace {

// Bytes of an oversized request discarded before the client is dropped.
constexpr size_t MaxDrain = size_t(1) << 20;

// The pipe is bound to the thread pool for the sake of its connections. The low
// bit keeps the completion of a transfer away from there.
HANDLE quiet(HANDLE event) { return HANDLE(ULONG_PTR(event) | 1); }

}

// Full access for SYSTEM, the game's own user and, when the game runs elevated,
// elevated administrators. A mandatory label at the game's own integrity level
// keeps out lower-integrity processes of the same user.
std::wstring Server::access()
{
	HANDLE token{};
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
		return {};
	alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
	alignas(TOKEN_MANDATORY_LABEL) BYTE label[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
	DWORD size = 0;
	const bool known = GetTokenInformation(token, TokenUser, user, sizeof(user), &size) &&
		GetTokenInformation(token, TokenIntegrityLevel, label, sizeof(label), &size);
	CloseHandle(token);
	wchar_t *sid{};
	if (!known || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(user)->User.Sid, &sid))
		return {};
	std::wstring text = L"D:P(A;;GA;;;SY)(A;;GA;;;";
	text += sid;
	text += L")";
	LocalFree(sid);

	const auto integrity = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(label)->Label.Sid;
	const DWORD rid = *GetSidSubAuthority(integrity, DWORD(*GetSidSubAuthorityCount(integrity)) - 1);
	if (rid >= SECURITY_MANDATORY_HIGH_RID)
		text += L"(A;;GA;;;BA)";
	text += L"S:(ML;;NWNR;;;";
	text += rid >= SECURITY_MANDATORY_SYSTEM_RID ? L"SI" : rid >= SECURITY_MANDATORY_HIGH_RID ? L"HI" :
		rid >= SECURITY_MANDATORY_MEDIUM_RID ? L"ME" : L"LW";
	text += L")";
	return text;
}

std::wstring Server::default_name()
{
	return L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId());
}

DWORD Server::start(const std::wstring &name, std::string version, CustomTimeout custom_timeout, Timeouts timeouts)
{
	if (running())
		return ERROR_ALREADY_INITIALIZED;
	build = std::move(version);
	custom = std::move(custom_timeout);
	limits = timeouts;

	const auto sddl = access();
	PSECURITY_DESCRIPTOR descriptor{};
	if (sddl.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
		const DWORD error = GetLastError();
		return error ? error : ERROR_INVALID_SECURITY_DESCR;
	}
	SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
	// A name that another process created first is refused, so that a
	// squatter cannot pose as the game.
	pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
		PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, DWORD(MaxRequest + 1), 0, &attributes);
	DWORD error = running() ? ERROR_SUCCESS : GetLastError();
	LocalFree(descriptor);
	if (!error) {
		transfer = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		connects = CreateThreadpoolIo(pipe, connected, this, nullptr);
		sessions = CreateThreadpoolWork(submitted, this, nullptr);
		if (!transfer || !quit || !connects || !sessions)
			error = GetLastError();
	}
	if (error) {
		stop();
		return error;
	}
	stopping = false;
	listen();
	return ERROR_SUCCESS;
}

void Server::stop()
{
	{
		std::lock_guard hold(lock);
		stopping = true;
	}
	changed.notify_all();
	if (quit)
		SetEvent(quit);
	if (running())
		CancelIoEx(pipe, &connecting);
	// The end of a connection runs a last session, which sees the flag.
	if (connects)
		WaitForThreadpoolIoCallbacks(connects, FALSE);
	if (sessions)
		WaitForThreadpoolWorkCallbacks(sessions, FALSE);
	if (running())
		CloseHandle(pipe);
	if (connects)
		CloseThreadpoolIo(connects);
	if (sessions)
		CloseThreadpoolWork(sessions);
	if (transfer)
		CloseHandle(transfer);
	if (quit)
		CloseHandle(quit);
	pipe = INVALID_HANDLE_VALUE;
	transfer = quit = nullptr;
	connects = nullptr;
	sessions = nullptr;
}

void CALLBACK Server::connected(PTP_CALLBACK_INSTANCE instance, void *self, void *, ULONG result, ULONG_PTR, PTP_IO)
{
	CallbackMayRunLong(instance);
	static_cast<Server *>(self)->session(result == NO_ERROR);
}

void CALLBACK Server::submitted(PTP_CALLBACK_INSTANCE instance, void *self, PTP_WORK)
{
	CallbackMayRunLong(instance);
	static_cast<Server *>(self)->session(true);
}

// Returns with the wait for a client under way or a session submitted. Gives up
// on a pipe that keeps failing, which then only refuses further clients.
void Server::listen()
{
	std::lock_guard hold(lock);
	for (int tries = 0; tries < 16 && !stopping; ++tries) {
		connecting = {};
		StartThreadpoolIo(connects);
		const DWORD error = ConnectNamedPipe(pipe, &connecting) ? ERROR_IO_PENDING : GetLastError();
		if (error == ERROR_IO_PENDING)
			return;
		CancelThreadpoolIo(connects);
		if (error == ERROR_PIPE_CONNECTED) {
			SubmitThreadpoolWork(sessions);
			return;
		}
		DisconnectNamedPipe(pipe); // that client has already left
	}
}

void Server::session(bool client)
{
	std::string message;
	while (client) {
		const auto got = read(message);
		if (got == Got::Closed)
			break;
		client = write(got == Got::TooLong ? error_reply({}, Error::TooLong) : handle(message));
	}
	DisconnectNamedPipe(pipe);
	listen();
}

// Waits for one transfer. On a timeout or stop it is cancelled and has finished
// before this returns.
bool Server::wait(OVERLAPPED &overlapped, DWORD timeout)
{
	const std::array<HANDLE, 2> events{transfer, quit};
	if (WaitForMultipleObjects(2, events.data(), FALSE, timeout) == WAIT_OBJECT_0)
		return true;
	CancelIoEx(pipe, &overlapped);
	DWORD unused = 0;
	GetOverlappedResult(pipe, &overlapped, &unused, TRUE);
	return false;
}

Server::Got Server::read(std::string &message)
{
	message.clear();
	std::array<char, MaxRequest + 1> buffer;
	bool too_long = false;
	size_t drained = 0;
	DWORD timeout = limits.idle;
	for (;;) {
		OVERLAPPED overlapped{};
		overlapped.hEvent = quiet(transfer);
		DWORD bytes = 0;
		BOOL done = ReadFile(pipe, buffer.data(), DWORD(buffer.size()), &bytes, &overlapped);
		DWORD error = done ? ERROR_SUCCESS : GetLastError();
		if (error == ERROR_IO_PENDING) {
			if (!wait(overlapped, timeout))
				return Got::Closed;
			done = GetOverlappedResult(pipe, &overlapped, &bytes, FALSE);
			error = done ? ERROR_SUCCESS : GetLastError();
		}
		if (error != ERROR_SUCCESS && error != ERROR_MORE_DATA)
			return Got::Closed;
		if (!too_long && error == ERROR_SUCCESS) {
			if (bytes > MaxRequest)
				return Got::TooLong;
			message.assign(buffer.data(), bytes);
			return Got::Message;
		}
		// Discard the rest of an oversized message, which has already arrived.
		too_long = true;
		drained += buffer.size();
		if (drained > MaxDrain)
			return Got::Closed;
		if (error == ERROR_SUCCESS)
			return Got::TooLong;
		timeout = limits.write;
	}
}

bool Server::write(const std::string &reply)
{
	OVERLAPPED overlapped{};
	overlapped.hEvent = quiet(transfer);
	DWORD bytes = 0;
	BOOL done = WriteFile(pipe, reply.data(), DWORD(reply.size()), &bytes, &overlapped);
	if (!done && GetLastError() == ERROR_IO_PENDING) {
		if (!wait(overlapped, limits.write))
			return false;
		done = GetOverlappedResult(pipe, &overlapped, &bytes, FALSE);
	}
	return done && bytes == reply.size();
}

std::string Server::handle(std::string_view message)
{
	DWORD limit = 0; // of a custom command
	auto parsed = parse(message, [&](std::string_view word) { return custom && (limit = custom(word)) != 0; });
	const auto &request = parsed.request;
	if (parsed.error != Error::None)
		return error_reply(request.id, parsed.error);

	std::unique_lock hold(lock);
	if (request.command == Command::Status)
		return status_reply(request.id, build, current, features);
	if (!current.ready)
		return error_reply(request.id, Error::NotReady);
	if (stopping)
		return error_reply(request.id, Error::Closing);
	if (request.command == Command::Reload) limit = limits.reload;
	else if (request.command != Command::Custom) limit = limits.reply;
	auto exchange = std::make_shared<Exchange>();
	exchange->request = std::move(parsed.request);
	queue.push_back(exchange);
	queued.store(true, std::memory_order_relaxed);
	changed.wait_for(hold, std::chrono::milliseconds(limit), [&] { return exchange->state == Exchange::State::Done || stopping; });
	if (exchange->state == Exchange::State::Done) {
		auto reply = std::move(exchange->reply);
		hold.unlock();
		try {
			auto text = reply.take();
			return text.size() > MaxReply ? error_reply(exchange->request.id, Error::TooLarge) : text;
		} catch (...) {
			return error_reply(exchange->request.id, Error::Failed);
		}
	}
	// A request still queued never runs. One already running finishes, but
	// its reply is lost.
	exchange->state = Exchange::State::Abandoned;
	std::erase(queue, exchange);
	queued.store(!queue.empty(), std::memory_order_relaxed);
	return error_reply(exchange->request.id, stopping ? Error::Closing : Error::Timeout);
}

std::vector<std::shared_ptr<Exchange>> Server::take()
{
	std::lock_guard hold(lock);
	queued.store(false, std::memory_order_relaxed);
	return std::exchange(queue, {});
}

bool Server::begin(Exchange &exchange)
{
	std::lock_guard hold(lock);
	if (exchange.state != Exchange::State::Queued)
		return false;
	exchange.state = Exchange::State::Running;
	return true;
}

bool Server::abandoned(const Exchange &exchange) const
{
	std::lock_guard hold(lock);
	return exchange.state == Exchange::State::Abandoned;
}

void Server::complete(Exchange &exchange, Reply reply)
{
	{
		std::lock_guard hold(lock);
		if (exchange.state == Exchange::State::Abandoned || exchange.state == Exchange::State::Done)
			return;
		exchange.reply = std::move(reply);
		exchange.state = Exchange::State::Done;
	}
	changed.notify_all();
}

void Server::publish(const Status &status)
{
	std::lock_guard hold(lock);
	current = status;
}

void Server::set_features(std::vector<std::string> names)
{
	std::lock_guard hold(lock);
	features = std::move(names);
}

Status Server::status() const
{
	std::lock_guard hold(lock);
	return current;
}

}
