#include "Commands.h"

#include "Camera.h"
#include "Control.h"
#include "SettingsCommand.h"
#include "Stage.h"
#include "stage/reply.h"
#include "unreal/Runtime.h"
#include "log.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <io.h>
#include <mutex>
#include <share.h>
#include <windows.h>

extern HINSTANCE migoto_handle;

namespace Mira::Control {
namespace {

// A plain decimal in full, as the protocol has them elsewhere.
bool number(const std::string &word, float &out)
{
	const auto end = word.data() + word.size();
	const auto read = std::from_chars(word.data(), end, out);
	return read.ec == std::errc() && read.ptr == end && std::isfinite(out);
}

std::string camera_status(const Call &call)
{
	const auto s = Camera::GetStatus();
	auto reply = reply_head(call.id, true);
	reply.field("enabled", s.enabled).field("ready", s.ready);
	if (!s.ready)
		reply.field("missing", std::string_view(s.missing));
	reply.field("on", s.on).field("held", s.held).field("playing", s.playing).field("input", s.input).field("pose", s.pose)
		.field("away", s.away).field("turned", s.turned).field("fov", s.fov)
		.field("beyond", s.beyond).field("keyframes", s.keyframes)
		.key("cost").number(double(s.cost), 1)
		.field("fade", std::string_view(s.fade == Camera::Fade::Cleared ? "gone" : s.fade == Camera::Fade::Watched ? "ready" : "game"))
		.field("fadeShaders", s.fadeCleared).field("fadeLeft", s.fadeLeft);
	return reply.close('}').take();
}

std::string camera_reply(const Call &call, Camera::Answer answer)
{
	switch (answer) {
	case Camera::Answer::Done: return done_reply(call.id);
	case Camera::Answer::Disabled: return error_reply(call.id, Error::Unsupported);
	case Camera::Answer::NotReady: return error_reply(call.id, Error::Unavailable);
	case Camera::Answer::NotOn: return error_reply(call.id, Error::Inactive);
	}
	return error_reply(call.id, Error::Failed);
}

std::optional<std::string> camera(const Call &call)
{
	using enum Camera::Action;
	struct Word { std::string_view first, second; Camera::Action action; };
	static constexpr Word words[] = {
		{"on", "", On}, {"off", "", Off}, {"hold", "", Hold}, {"resume", "", Resume}, {"reset", "", Reset}, {"shot", "", Shot}, {"around", "", Around},
		{"path", "add", PathAdd}, {"path", "play", PathPlay}, {"path", "clear", PathClear}, {"path", "save", PathSave}, {"path", "load", PathLoad},
		{"pose", "hold", PoseHold}, {"pose", "release", PoseRelease},
	};
	const auto &args = call.args;
	if (args.empty())
		return camera_status(call);
	if (args[0] == "fov") {
		float fov = 0, offset = 0;
		if (args.size() < 2 || args.size() > 3 || (args[1] != "off" && !number(args[1], fov)) || (args.size() == 3 && !number(args[2], offset)))
			return error_reply(call.id, Error::Malformed);
		return camera_reply(call, Camera::SetLens(fov, offset));
	}
	const std::string_view second = args.size() > 1 ? std::string_view(args[1]) : std::string_view();
	if (args.size() <= 2)
		for (const auto &word : words)
			if (word.first == args[0] && word.second == second)
				return camera_reply(call, Camera::Act(word.action));
	return error_reply(call.id, Error::Malformed);
}

std::optional<std::string> motion(const Call &call)
{
	const auto reply = StageCommand(call.args);
	auto text = reply_head(call.id, !reply.error).take(); // an open object
	if (reply.error)
		return text + ",\"error\":\"" + reply.error + "\"}";
	return text + (reply.fields.empty() ? "" : ",") + reply.fields + "}";
}

constexpr std::string_view log_levels[] = {"off", "warning", "info", "debug"}; // as LogVerbosity
std::string_view level_name(int level) { return log_levels[std::clamp(level, 0, 3)]; }

std::string diagnostics_status(const Call &call)
{
	struct _stat64 file{};
	auto reply = reply_head(call.id, true);
	reply.field("level", level_name(int(gLogVerbosity))).field("configured", level_name(configured_log_level)).key("bytes");
	if (LogFile && !_fstat64(_fileno(LogFile), &file)) reply.integer(file.st_size);
	else reply.null();
	return reply.close('}').take();
}

// The log beside the runtime, as LoadConfigFile() opens it, when it was off so far.
bool open_log()
{
	wchar_t path[MAX_PATH];
	if (LogFile)
		return true;
	if (!GetModuleFileNameW(migoto_handle, path, MAX_PATH))
		return false;
	wcscpy_s(wcsrchr(path, L'\\') + 1, MAX_PATH - (wcsrchr(path, L'\\') + 1 - path), L"d3d11_log.txt");
	LogFile = _wfsopen(path, L"w", _SH_DENYNO);
	return LogFile;
}

std::optional<std::string> diagnostics(const Call &call)
{
	const auto &args = call.args;
	if (args.size() == 1 && args[0] == "flush") {
		if (LogFile && (fflush(LogFile) || _commit(_fileno(LogFile))))
			return error_reply(call.id, Error::Failed);
	} else if (args.size() == 1) {
		const auto word = std::find(std::begin(log_levels), std::end(log_levels), args[0]);
		if (word == std::end(log_levels) && args[0] != "default")
			return error_reply(call.id, Error::Malformed);
		const auto level = args[0] == "default" ? LogVerbosity(configured_log_level) : LogVerbosity(word - log_levels);
		if (level != LogVerbosity::DISABLED && !open_log())
			return error_reply(call.id, Error::Failed);
		LogWarning("Control diagnostics request=%.*s level=%s\n", int(call.id.size()), call.id.data(), level_name(int(level)).data());
		gLogVerbosity = level;
		gLogDebug = level == LogVerbosity::DEBUG;
		if (LogFile)
			fflush(LogFile);
	} else if (!args.empty()) {
		return error_reply(call.id, Error::Malformed);
	}
	return diagnostics_status(call);
}

std::optional<std::string> settings(const Call &call)
{
	return settings_reply(call, [](const std::string &line) { LogInfo("%s\n", line.c_str()); });
}

}

int configured_log_level = 0;

void RegisterCommands()
{
	static std::once_flag once;
	std::call_once(once, [] {
		add_command("camera", camera);
		add_feature("camera");
		add_feature("camera_input");
		add_feature("no_fade");
		add_feature("freeze_pose");
		add_feature("camera_around");
		add_command("motion", motion);
		add_feature("motion");
		add_command("settings", settings);
		add_feature("settings");
		add_command("diagnostics", diagnostics);
		add_feature("diagnostics");
		Unreal::RegisterCommand();
	});
}

}
