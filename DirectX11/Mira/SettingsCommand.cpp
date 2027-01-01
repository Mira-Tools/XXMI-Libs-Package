#include "SettingsCommand.h"
#include "SettingsFiles.h"

namespace Mira::Control {

std::string settings_reply(const Call &call, void (*log)(const std::string &line))
{
	const auto &modules = SettingsFiles::Modules();
	for (const auto &name : call.args)
		if (std::none_of(modules.begin(), modules.end(), [&](const auto &m) { return m->name == name; }))
			return error_reply(call.id, Error::NotFound);
	const auto changes = SettingsFiles::ReadChanged(call.args);

	auto w = reply_head(call.id, true);
	const auto names = [&](std::string_view key, const std::vector<std::string> &list) {
		w.key(key).open('[');
		for (const auto &name : list)
			w.text(name);
		w.close(']');
	};
	names("read", changes.read);
	names("unchanged", changes.unchanged);
	w.key("failed").open('[');
	for (const auto &p : changes.failed) {
		w.open('{').field("file", std::string_view(p.file)).key("line");
		if (p.line) w.integer(p.line);
		else w.null();
		w.field("problem", std::string_view(p.what)).close('}');
	}
	w.close(']').field("reload", changes.reload);

	if (changes.news) {
		std::string line = "Control settings request=" + std::string(call.id) + " read=";
		for (const auto &name : changes.read)
			line += (&name == changes.read.data() ? "" : ",") + name;
		line += " failed=";
		for (const auto &p : changes.failed)
			line += (&p == changes.failed.data() ? "" : ",") + p.file;
		log(line + (changes.reload ? " reload=1" : " reload=0"));
	}
	return w.close('}').take();
}

}
