#include "Commands.h"

#include "Camera.h"
#include "Control.h"
#include "SettingsCommand.h"
#include "Stage.h"
#include "stage/reply.h"
#include "unreal/Runtime.h"
#include "log.h"

#include <charconv>
#include <cmath>
#include <mutex>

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
	reply.field("on", s.on).field("held", s.held).field("playing", s.playing)
		.field("away", s.away).field("turned", s.turned).field("fov", s.fov)
		.field("beyond", s.beyond).field("keyframes", s.keyframes)
		.key("cost").number(double(s.cost), 1);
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
		{"on", "", On}, {"off", "", Off}, {"hold", "", Hold}, {"resume", "", Resume}, {"reset", "", Reset}, {"shot", "", Shot},
		{"path", "add", PathAdd}, {"path", "play", PathPlay}, {"path", "clear", PathClear}, {"path", "save", PathSave}, {"path", "load", PathLoad},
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

std::optional<std::string> settings(const Call &call)
{
	return settings_reply(call, [](const std::string &line) { LogInfo("%s\n", line.c_str()); });
}

}

void RegisterCommands()
{
	static std::once_flag once;
	std::call_once(once, [] {
		add_command("camera", camera);
		add_feature("camera");
		add_command("motion", motion);
		add_feature("motion");
		add_command("settings", settings);
		add_feature("settings");
		Unreal::RegisterCommand();
	});
}

}
