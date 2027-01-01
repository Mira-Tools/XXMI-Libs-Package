#include "Bridge.h"

#include <malloc.h>

#include <algorithm>

namespace Mira::Unreal {
namespace {

constexpr uint64_t LookAgainMs = 5000, LookAgainLatestMs = 80000;
constexpr int32_t SmallTable = 20000, MostObjects = 8'000'000; // what is searched at once, and what a count can be
constexpr int Batch = 64;                                      // objects between two looks at the clock
constexpr size_t MostWanted = 256;

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; }

uint64_t hash(std::string_view lower_text)
{
	uint64_t h = 0xcbf29ce484222325;
	for (const char c : lower_text)
		h = (h ^ uint8_t(c)) * 0x100000001b3;
	return h;
}

// The text in front of a number as names have it, "Actor_12", and what the name then has as its number.
std::pair<std::string_view, int32_t> split(std::string_view text)
{
	const size_t mark = text.rfind('_');
	if (mark == text.npos || !mark || mark + 1 == text.size() || text.size() - mark > 10 || (text[mark + 1] == '0' && mark + 2 != text.size()))
		return {text, 0};
	int32_t number = 0;
	for (const char c : text.substr(mark + 1)) {
		if (c < '0' || c > '9')
			return {text, 0};
		number = number * 10 + (c - '0');
	}
	return {text.substr(0, mark), number + 1};
}

ReflectedParamKind kind_of(std::string_view field)
{
	struct Kind { std::string_view field; ReflectedParamKind kind; };
	using enum ReflectedParamKind;
	static constexpr Kind kinds[] = {
		{"BoolProperty", Bool}, {"IntProperty", Int}, {"ByteProperty", Int}, {"EnumProperty", Int}, {"Int8Property", Int}, {"Int16Property", Int},
		{"Int64Property", Int}, {"UInt16Property", Int}, {"UInt32Property", Int}, {"UInt64Property", Int}, {"FloatProperty", Float}, {"DoubleProperty", Double},
		{"StrProperty", String}, {"NameProperty", Name}, {"TextProperty", Text}, {"ObjectProperty", Object}, {"ClassProperty", Object}, {"InterfaceProperty", Object},
		{"StructProperty", Struct}, {"ArrayProperty", Array},
	};
	for (const auto &k : kinds)
		if (k.field == field)
			return k.kind;
	return Unknown;
}

// Everything that is an error, as the game's own code is on the stack and nothing of ours has to be undone there. What a
// debugger is told by an exception goes on its way.
int fatal(DWORD code) { return code >= 0xc0000000 ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH; }

DWORD call_guarded(ProcessEventFn event, void *object, void *function, void *params)
{
	DWORD code = 0;
	__try {
		event(object, function, params);
		return 0;
	} __except (fatal(code = GetExceptionCode())) {
		if (code == EXCEPTION_STACK_OVERFLOW)
			_resetstkoflw();
		return code;
	}
}

bool change_guarded(volatile LONG *at, LONG bits, bool set)
{
	__try {
		if (set) InterlockedOr(at, bits);
		else InterlockedAnd(at, ~bits);
		return true;
	} __except (fatal(GetExceptionCode())) {
		return false;
	}
}

}

std::string Lower(std::string_view text)
{
	std::string out(text);
	for (char &c : out)
		c = lower(c);
	return out;
}

std::string Narrow(const wchar_t *text, size_t length)
{
	std::string out(size_t(WideCharToMultiByte(CP_UTF8, 0, text, int(length), nullptr, 0, nullptr, nullptr)), '\0');
	WideCharToMultiByte(CP_UTF8, 0, text, int(length), out.data(), int(out.size()), nullptr, nullptr);
	return out;
}

OwnedUeFString::OwnedUeFString(std::string_view utf8)
{
	storage.resize(size_t(MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), nullptr, 0)));
	MultiByteToWideChar(CP_UTF8, 0, utf8.data(), int(utf8.size()), storage.data(), int(storage.size()));
	// An empty one has no memory at all.
	if (!storage.empty())
		view = {storage.data(), int32_t(storage.size() + 1), int32_t(storage.size() + 1)};
}

Deadline::Deadline(int microseconds)
{
	static const LONGLONG each = [] {
		LARGE_INTEGER frequency;
		QueryPerformanceFrequency(&frequency);
		return frequency.QuadPart;
	}();
	QueryPerformanceCounter(&until_);
	until_.QuadPart += each * microseconds / 1000000;
}

bool Deadline::Over() const
{
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return now.QuadPart >= until_.QuadPart;
}

void Bridge::Bind(const Layout &layout, const Symbols &symbols, Tier tier)
{
	Unbind();
	layout_ = layout;
	symbols_ = symbols;
	tier_ = tier;
	memory.Renew();
}

void Bridge::Unbind()
{
	tier_ = Tier::None;
	symbols_ = {};
	call_faults_ = 0;
	ForgetMap();
	wanted_.clear();
	searching_ = 0;
	types_.clear();
	type_known_.clear();
	type_list_.clear();
	type_classes_.clear();
	names_.clear();
	pinned.clear();
}

void Bridge::Limit(Tier tier) { tier_ = std::min(tier_, tier); }

void *Bridge::Pointer(const void *object, uint32_t offset) const
{
	void *const p = memory.At<void *>(object, offset);
	return IsPointer(p) ? p : nullptr;
}

// ---- Names

bool Bridge::Read(UeFName name, Letters &out) const
{
	const auto id = uint32_t(name.comparison_index);
	if (id >> 16 >= 8192 || !symbols_.name_blocks)
		return false;
	const auto *block = memory.At<const uint8_t *>(symbols_.name_blocks + (id >> 16));
	if (!IsPointer(block))
		return false;
	const uint8_t *entry = block + size_t(id & 0xffff) * layout_.name_stride;
	uint16_t header = 0;
	if (!memory.Get(entry, layout_.name_header, header))
		return false;
	out.count = header >> layout_.name_length_shift & layout_.name_length_mask;
	out.wide = header & 1;
	const size_t size = out.count * (out.wide ? 2 : 1);
	return out.count && size <= sizeof(out.at) && memory.Copy(out.at, entry + layout_.name_text, size);
}

std::string Bridge::Text(UeFName name) const
{
	Letters letters;
	if (!Read(name, letters))
		return {};
	std::string out;
	if (letters.wide) {
		wchar_t wide[1024];
		std::memcpy(wide, letters.at, letters.count * 2);
		out = Narrow(wide, letters.count);
	} else {
		// Windows-1252 in the engine, and ASCII in all but a few:
		for (size_t i = 0; i < letters.count; ++i) {
			const auto c = uint8_t(letters.at[i]);
			if (c < 0x80) out += char(c);
			else { out += char(0xc0 | c >> 6); out += char(0x80 | (c & 0x3f)); }
		}
	}
	if (name.number > 0)
		out += '_' + std::to_string(name.number - 1);
	return out;
}

bool Bridge::NameIs(UeFName name, std::string_view wanted) const
{
	if (name.number) {
		const auto [base, number] = split(wanted);
		return number == name.number && NameIs({name.comparison_index, 0}, base);
	}
	Letters letters;
	if (!Read(name, letters))
		return false;
	if (letters.wide)
		return Lower(Text(name)) == wanted;
	return letters.count == wanted.size() && std::equal(wanted.begin(), wanted.end(), letters.at, [](char a, char b) { return a == lower(b); });
}

UeFName Bridge::MakeName(std::string_view text)
{
	if (text.empty() || text.size() > 1023)
		return {};
	std::string key = Lower(text);
	if (const auto it = names_.find(key); it != names_.end())
		return it->second;
	// The engine knows whether it has the name, and makes it otherwise.
	void *const library = DefaultOf(FindClass("KismetStringLibrary"));
	const auto function = library ? FindFunction(ClassOf(library), "Conv_StringToName") : nullptr;
	alignas(16) uint8_t params[64]{};
	if (!function || function->size > sizeof(params) || function->params.size() != 2 || function->params[0].element_size != sizeof(UeFString) ||
			!function->params[1].is_return_param || function->params[1].element_size != sizeof(UeFName))
		return {};
	const OwnedUeFString string(text);
	std::memcpy(params + function->params[0].offset, &string.View(), sizeof(UeFString));
	if (!Invoke(library, *function, params))
		return {};
	UeFName out;
	std::memcpy(&out, params + function->params[1].offset, sizeof(out));
	if (!out.IsNone())
		names_.emplace(std::move(key), out);
	return out;
}

// ---- Objects

int32_t Bridge::ObjectCount() const
{
	const int32_t count = memory.At<int32_t>(reinterpret_cast<const uint8_t *>(symbols_.objects) + layout_.objects_count);
	return symbols_.objects && count > 0 && count <= MostObjects ? count : 0;
}

void *Bridge::ObjectAt(int32_t index, uint32_t *flags, int32_t *serial) const
{
	if (index < 0 || index >= ObjectCount())
		return nullptr;
	const auto *chunks = memory.At<uint8_t *const *>(symbols_.objects);
	const auto at = uint32_t(index);
	const uint8_t *const chunk = memory.At<const uint8_t *>(chunks ? chunks + at / layout_.chunk_items : nullptr);
	if (!IsPointer(chunk))
		return nullptr;
	const uint8_t *const item = chunk + size_t(at % layout_.chunk_items) * layout_.item_size;
	void *const object = memory.At<void *>(item, layout_.item_object);
	if (flags)
		*flags = memory.At<uint32_t>(item, layout_.item_flags);
	if (serial)
		*serial = memory.At<int32_t>(item, layout_.item_serial);
	return IsPointer(object) ? object : nullptr;
}

bool Bridge::IsAlive(const void *object) const
{
	if (!IsPointer(object))
		return false;
	int32_t index = -1;
	uint32_t item = 0, flags = 0;
	// An object that is still being loaded by another thread does not count yet.
	return memory.Get(object, layout_.object_index, index) && ObjectAt(index, &item) == object &&
		!(item & (InternalPendingKill | InternalUnreachable | InternalAsyncLoading)) && memory.Get(object, layout_.object_flags, flags) &&
		!(flags & (RF_BeginDestroyed | RF_FinishDestroyed | RF_NeedLoad));
}

UeWeakObjectHandle Bridge::MakeWeak(const void *object) const
{
	UeWeakObjectHandle out;
	if (!IsAlive(object))
		return out;
	out.object_index = memory.At<int32_t>(object, layout_.object_index);
	ObjectAt(out.object_index, nullptr, &out.serial_number);
	out.expected_ptr = const_cast<void *>(object);
	out.expected_class = ClassOf(object);
	out.expected_outer = OuterOf(object);
	out.expected_vtable = Pointer(object, 0);
	out.expected_name = NameOf(object);
	return out;
}

void *Bridge::ResolveWeak(const UeWeakObjectHandle &handle) const
{
	void *const object = handle.expected_ptr;
	if (!object || !IsAlive(object) || memory.At<int32_t>(object, layout_.object_index) != handle.object_index)
		return nullptr;
	int32_t serial = 0;
	ObjectAt(handle.object_index, nullptr, &serial);
	if (handle.serial_number && serial != handle.serial_number)
		return nullptr;
	return ClassOf(object) == handle.expected_class && OuterOf(object) == handle.expected_outer && Pointer(object, 0) == handle.expected_vtable &&
		NameOf(object) == handle.expected_name ? object : nullptr;
}

void *Bridge::ResolveWeak(int32_t index, int32_t serial) const
{
	int32_t own = 0;
	void *const object = serial ? ObjectAt(index, nullptr, &own) : nullptr;
	return object && own == serial && IsAlive(object) ? object : nullptr;
}

std::string Bridge::PathOf(const void *object) const
{
	std::vector<std::string> parts;
	for (const void *at = object; at && parts.size() < 32; at = OuterOf(at))
		parts.push_back(ObjectName(at));
	std::string out;
	for (size_t i = parts.size(); i--;) {
		// Package.Object:Inside.Further
		if (const size_t depth = parts.size() - 1 - i; depth)
			out += depth == 2 ? ':' : '.';
		out += parts[i];
	}
	return out;
}

bool Bridge::IsDefault(const void *object) const
{
	for (int depth = 0; object && depth < 8; ++depth, object = OuterOf(object))
		if (memory.At<uint32_t>(object, layout_.object_flags) & (RF_ClassDefaultObject | RF_ArchetypeObject))
			return true;
	return false;
}

bool Bridge::ClassIs(const void *cls, std::string_view wanted) const
{
	for (int depth = 0; cls && depth < 64; ++depth, cls = SuperOf(cls))
		if (NameIs(NameOf(cls), wanted))
			return true;
	return false;
}

bool Bridge::SetRoot(void *object, bool root)
{
	uint32_t flags = 0;
	const int32_t index = memory.At<int32_t>(object, layout_.object_index);
	if (tier_ != Tier::Full || !IsAlive(object) || ObjectAt(index, &flags) != object || !!(flags & InternalRootSet) == root)
		return false;
	const auto *chunks = memory.At<uint8_t *const *>(symbols_.objects);
	uint8_t *const chunk = memory.At<uint8_t *>(chunks + uint32_t(index) / layout_.chunk_items);
	uint8_t *const at = chunk + size_t(uint32_t(index) % layout_.chunk_items) * layout_.item_size + layout_.item_flags;
	return memory.Writable(at, sizeof(LONG)) && change_guarded(reinterpret_cast<volatile LONG *>(at), LONG(InternalRootSet), root);
}

// ---- Searches

bool Bridge::IsType(const void *cls)
{
	const auto [it, fresh] = type_classes_.emplace(cls, false);
	if (fresh)
		it->second = ClassIs(cls, "class") || ClassIs(cls, "scriptstruct") || ClassIs(cls, "enum");
	return it->second;
}

void Bridge::AddType(UeFName name, int32_t index)
{
	const auto [it, fresh] = type_known_.emplace(index, name.comparison_index);
	if (!fresh && it->second == name.comparison_index)
		return;
	it->second = name.comparison_index;
	if (fresh)
		type_list_.push_back(index);
	types_.emplace(hash(Lower(Text({name.comparison_index, 0}))), index);
}

void Bridge::Know(void *cls)
{
	if (IsAlive(cls) && IsType(ClassOf(cls)))
		AddType(NameOf(cls), memory.At<int32_t>(cls, layout_.object_index));
}

void Bridge::End(Wanted &wanted)
{
	wanted.left = 0;
	wanted.ended_ms = GetTickCount64();
	// What was not there so often is hardly there the next time. Another map begins anew.
	wanted.rest_ms = std::min(std::max(wanted.rest_ms * 2, LookAgainMs), LookAgainLatestMs);
	wanted.classes.clear();
	--searching_;
}

void Bridge::Visit(void *object, const void *cls, UeFName name, int32_t index)
{
	for (Wanted &w : wanted_) {
		if (w.left <= 0)
			continue;
		switch (w.kind) {
		case Wanted::Types:
			if (IsType(cls) && IsAlive(object))
				AddType(name, index);
			break;
		case Wanted::Named:
			if (NameIs(name, w.name) && (w.path.empty() || Lower(PathOf(object)) == w.path) && IsAlive(object)) {
				w.found = MakeWeak(object);
				End(w);
			}
			break;
		case Wanted::Instance: {
			const auto [it, fresh] = w.classes.emplace(cls, false);
			if (fresh)
				it->second = ClassIs(cls, w.name);
			if (it->second && !IsDefault(object) && IsAlive(object)) {
				w.found = MakeWeak(object);
				End(w);
			}
			break;
		}
		}
	}
}

bool Bridge::Search(const Deadline &deadline)
{
	const size_t head = std::max({layout_.object_index + 4, layout_.object_class + 8, layout_.object_name + 8});
	uint8_t items[Batch * 64], object_head[256];
	if (layout_.item_size > 64 || head > sizeof(object_head))
		return false;
	while (searching_) {
		const int32_t count = ObjectCount();
		if (!count) {
			for (Wanted &w : wanted_)
				if (w.left > 0)
					End(w);
			break;
		}
		if (cursor_ >= count)
			cursor_ = 0;
		const auto chunk_items = int32_t(layout_.chunk_items);
		const int32_t n = std::min({Batch, count - cursor_, chunk_items - cursor_ % chunk_items});
		const auto *chunks = memory.At<uint8_t *const *>(symbols_.objects);
		const uint8_t *chunk = memory.At<const uint8_t *>(chunks ? chunks + cursor_ / chunk_items : nullptr);
		if (IsPointer(chunk) && memory.Copy(items, chunk + size_t(cursor_ % chunk_items) * layout_.item_size, size_t(n) * layout_.item_size))
			for (int32_t i = 0; i < n; ++i) {
				void *object;
				std::memcpy(&object, items + size_t(i) * layout_.item_size + layout_.item_object, sizeof(object));
				if (!IsPointer(object) || !memory.Copy(object_head, object, head))
					continue;
				void *cls;
				UeFName name;
				std::memcpy(&cls, object_head + layout_.object_class, sizeof(cls));
				std::memcpy(&name, object_head + layout_.object_name, sizeof(name));
				if (IsPointer(cls))
					Visit(object, cls, name, cursor_ + i);
			}
		cursor_ += n;
		for (Wanted &w : wanted_)
			if (w.left > 0 && (w.left -= n) <= 0)
				End(w);
		if (deadline.Over())
			break;
	}
	return searching_ > 0;
}

// What was found, or null, and then the search begins or goes on.
void *Bridge::Look(Wanted::Kind kind, std::string_view name, std::string_view path, bool *searching)
{
	if (searching)
		*searching = false;
	const int32_t count = ObjectCount();
	if (!IsReady() || !count)
		return nullptr;
	auto it = std::find_if(wanted_.begin(), wanted_.end(), [&](const Wanted &w) { return w.kind == kind && w.name == name && w.path == path; });
	if (it == wanted_.end()) {
		if (wanted_.size() >= MostWanted) {
			// The one that ended the longest ago:
			auto old = wanted_.end();
			for (auto w = wanted_.begin(); w != wanted_.end(); ++w)
				if (w->left <= 0 && (old == wanted_.end() || w->ended_ms < old->ended_ms))
					old = w;
			if (old == wanted_.end())
				return nullptr;
			wanted_.erase(old);
		}
		it = wanted_.insert(wanted_.end(), {kind, std::string(name), std::string(path)});
	}
	if (it->left <= 0) {
		if (void *const found = ResolveWeak(it->found))
			return found;
		if (it->ended_ms && GetTickCount64() - it->ended_ms < it->rest_ms)
			return nullptr;
		it->found = {};
		it->left = count;
		++searching_;
		if (count <= SmallTable)
			Search(Deadline(1'000'000));
		if (it->left <= 0)
			return ResolveWeak(it->found);
	}
	if (searching)
		*searching = true;
	return nullptr;
}

bool Bridge::FindTypes()
{
	bool searching = false;
	Look(Wanted::Types, {}, {}, &searching);
	return !searching;
}

void *Bridge::FindClass(std::string_view name, bool *searching)
{
	if (searching)
		*searching = false;
	if (!IsReady() || name.empty())
		return nullptr;
	const std::string wanted = Lower(name);
	const auto known = [&] {
		void *out = nullptr;
		const auto [first, last] = types_.equal_range(hash(split(wanted).first)); // kept without their numbers
		for (auto it = first; it != last; ++it) {
			void *const type = ObjectAt(it->second);
			if (!type || !IsAlive(type) || !NameIs(NameOf(type), wanted) || !IsType(ClassOf(type)))
				continue;
			if (ClassIs(ClassOf(type), "class"))
				return type;
			out = type;
		}
		return out;
	};
	if (void *const type = known())
		return type;
	Look(Wanted::Types, {}, {}, searching);
	return known();
}

void *Bridge::DefaultOf(const void *cls) const
{
	void *const object = cls ? Pointer(cls, layout_.class_default) : nullptr;
	return object && IsAlive(object) && ClassOf(object) == cls ? object : nullptr;
}

void *Bridge::FindObject(std::string_view path_or_name, bool *searching)
{
	if (searching)
		*searching = false;
	std::string wanted = Lower(path_or_name);
	constexpr std::string_view prefix = "default__";
	if (wanted.starts_with(prefix))
		return DefaultOf(FindClass(std::string_view(wanted).substr(prefix.size()), searching));
	const size_t last = wanted.find_last_of("/.:");
	if (wanted.empty() || last == wanted.size() - 1)
		return nullptr;
	if (last == wanted.npos)
		return Look(Wanted::Named, wanted, {}, searching);
	const std::string name = wanted.substr(last + 1);
	// "/Game/Role/Body" means the asset in the package of that name.
	if (wanted[last] == '/')
		wanted += '.' + name;
	return Look(Wanted::Named, name, wanted, searching);
}

void *Bridge::FindInstance(std::string_view class_name, bool *searching)
{
	if (searching)
		*searching = false;
	return class_name.empty() ? nullptr : Look(Wanted::Instance, Lower(class_name), {}, searching);
}

void Bridge::ForgetMap()
{
	functions_.clear();
	members_.clear();
	type_classes_.clear();
	std::erase_if(wanted_, [](const Wanted &w) { return w.left <= 0; });
}

// ---- Members

bool Bridge::Describe(const void *field, PropertyInfo &out) const
{
	if (!IsPointer(field) || !memory.Get(field, layout_.ffield_name, out.name) || !memory.Get(field, layout_.property_offset, out.offset) ||
			!memory.Get(field, layout_.property_size, out.size) || !memory.Get(field, layout_.property_dim, out.dim) || !memory.Get(field, layout_.property_flags, out.flags))
		return false;
	const void *const cls = Pointer(field, layout_.ffield_class);
	UeFName kind;
	if (!cls || !memory.Get(cls, layout_.ffield_class_name, kind))
		return false;
	out.field = field;
	out.kind = Text(kind);
	return out.size >= 0 && out.size < 0x1000000 && out.dim > 0 && out.dim < 0x10000 && out.offset < 0x1000000 && out.kind.ends_with("Property");
}

void Bridge::EachProperty(const void *structure, const std::function<bool(const PropertyInfo &)> &each) const
{
	const void *field = structure ? Pointer(structure, layout_.struct_fields) : nullptr;
	for (int i = 0; field && i < 8192; ++i, field = Pointer(field, layout_.ffield_next)) {
		PropertyInfo info;
		if (!Describe(field, info) || !each(info))
			return;
	}
}

void Bridge::EachFunction(const void *structure, const std::function<bool(void *)> &each) const
{
	void *function = structure ? Pointer(structure, layout_.struct_children) : nullptr;
	for (int i = 0; function && i < 16384; ++i, function = Pointer(function, layout_.field_next))
		if (!IsAlive(function) || !each(function))
			return;
}

std::string Bridge::TypeOf(const PropertyInfo &property, int depth) const
{
	std::string out = property.kind.substr(0, property.kind.size() - std::min<size_t>(property.kind.size(), 8));
	const auto named = [&](uint32_t at) {
		const void *const object = Pointer(property.field, at);
		if (object && IsAlive(object))
			out += '<' + ObjectName(object) + '>';
	};
	const auto inner = [&](uint32_t at) {
		PropertyInfo info;
		return depth < 4 && Describe(Pointer(property.field, at), info) ? TypeOf(info, depth + 1) : std::string("?");
	};
	if (property.kind == "StructProperty") named(layout_.property_struct);
	else if (property.kind == "ByteProperty") named(layout_.byte_enum);
	else if (property.kind == "EnumProperty") named(layout_.enum_enum);
	else if (property.kind == "ArrayProperty" || property.kind == "SetProperty") out += '<' + inner(layout_.property_inner) + '>';
	else if (property.kind == "MapProperty") out += '<' + inner(layout_.property_inner) + ',' + inner(layout_.property_inner + 8) + '>';
	else if (property.kind.ends_with("ObjectProperty") || property.kind.ends_with("ClassProperty") || property.kind == "InterfaceProperty") named(layout_.property_class);
	if (property.dim > 1)
		out += '[' + std::to_string(property.dim) + ']';
	return out;
}

std::optional<Bridge::Bits> Bridge::BitsOf(const void *field) const
{
	uint8_t bits[4];
	if (!field || !memory.Get(field, layout_.bool_bits, bits) || !bits[0] || bits[0] > 8 || bits[1] >= 8 || !bits[2] || !bits[3])
		return {};
	return Bits{bits[1], bits[2], bits[3]};
}

std::shared_ptr<const ReflectedFunction> Bridge::ReadFunction(void *function) const
{
	auto out = std::make_shared<ReflectedFunction>();
	out->object = function;
	out->weak = MakeWeak(function);
	out->name = ObjectName(function);
	uint8_t count = 0;
	if (!out->weak.IsSet() || !memory.Get(function, layout_.function_flags, out->flags) || !memory.Get(function, layout_.function_size, out->size) ||
			!memory.Get(function, layout_.function_params, count))
		return nullptr;
	bool good = true;
	EachProperty(function, [&](const PropertyInfo &p) {
		// What follows are the variables of a blueprint.
		if (!(p.flags & CPF_Parm))
			return false;
		ReflectedParamInfo param;
		param.name = Text(p.name);
		param.offset = p.offset;
		param.element_size = p.size * p.dim;
		param.property_flags = p.flags;
		param.kind = kind_of(p.kind);
		param.is_return_param = (p.flags & CPF_ReturnParm) != 0;
		param.is_out_param = (p.flags & CPF_OutParm) != 0;
		if (param.kind == ReflectedParamKind::Bool) {
			const auto bits = BitsOf(p.field);
			param.is_bool = bits.has_value();
			if (bits) {
				param.bool_byte_offset = bits->byte;
				param.bool_byte_mask = bits->write;
				param.bool_field_mask = bits->own;
			}
		}
		good = good && size_t(param.offset) + size_t(param.element_size) <= out->size;
		out->params.push_back(std::move(param));
		return out->params.size() < 256;
	});
	// Half of the parameters would be worse than none.
	return good && out->params.size() == count ? out : nullptr;
}

std::shared_ptr<const ReflectedFunction> Bridge::FindFunction(const void *cls, std::string_view name)
{
	if (!cls || name.empty())
		return nullptr;
	const std::string wanted = Lower(name);
	Key key{cls, wanted};
	if (const auto it = functions_.find(key); it != functions_.end()) {
		if (ResolveWeak(it->second.cls) == cls && (!it->second.function || ResolveWeak(it->second.function->weak)))
			return it->second.function;
		functions_.erase(it);
	}
	KnownFunction known{MakeWeak(cls), nullptr};
	void *found = nullptr;
	for (const void *at = cls; at && !found; at = SuperOf(at))
		EachFunction(at, [&](void *function) {
			if (NameIs(NameOf(function), wanted))
				found = function;
			return !found;
		});
	if (found)
		known.function = ReadFunction(found);
	return functions_.emplace(std::move(key), std::move(known)).first->second.function;
}

const Bridge::Member *Bridge::FindMember(const void *cls, std::string_view path)
{
	if (!cls || path.empty())
		return nullptr;
	Key key{cls, Lower(path)};
	auto it = members_.find(key);
	if (it != members_.end() && ResolveWeak(it->second.cls) != cls) {
		members_.erase(it);
		it = members_.end();
	}
	if (it == members_.end()) {
		const std::string &wanted = key.name;
		Member member;
		member.cls = MakeWeak(cls);
		const void *owner = cls;
		for (size_t start = 0; start <= wanted.size() && owner;) {
			const size_t dot = std::min(wanted.find('.', start), wanted.size());
			const std::string_view part = std::string_view(wanted).substr(start, dot - start);
			PropertyInfo found;
			for (const void *at = owner; at && !found.field; at = SuperOf(at))
				EachProperty(at, [&](const PropertyInfo &p) {
					if (NameIs(p.name, part))
						found = p;
					return !found.field;
				});
			member.field = found.field;
			member.offset += found.offset;
			member.size = found.size * found.dim;
			member.weak = found.kind == "WeakObjectProperty";
			if (!found.field || dot == wanted.size())
				break;
			owner = found.kind == "StructProperty" ? Pointer(found.field, layout_.property_struct) : nullptr;
			member.field = owner; // until the next part is found
			start = dot + 1;
		}
		it = members_.emplace(std::move(key), member).first;
	}
	return it->second.field ? &it->second : nullptr;
}

// ---- Changing things

bool Bridge::Write(void *to, const void *from, size_t size) { return tier_ == Tier::Full && memory.Store(to, from, size); }

bool Bridge::Invoke(void *object, const ReflectedFunction &function, void *params)
{
	if (tier_ != Tier::Full || CallsEnded() || function.faults >= 2 || function.flags & FUNC_Net || !IsAlive(object) || ResolveWeak(function.weak) != function.object)
		return false;
	void *const *const table = memory.At<void *const *>(object);
	void *const event = memory.At<void *>(table ? table + layout_.process_event : nullptr);
	if (!event || !memory.Executable(event, 1))
		return false;
	const Deadline brief(200);
	const DWORD code = call_guarded(reinterpret_cast<ProcessEventFn>(event), object, function.object, params);
	// One that took a while may have freed anything. After a small one the pages are as they were, and asking about them
	// again would take longer than the call.
	if (code || brief.Over())
		memory.Renew();
	if (!code)
		return true;
	++function.faults;
	char text[32];
	snprintf(text, sizeof(text), " exception=%08lx", code);
	Log("Game layer: " + function.name + " failed" + text + (function.faults >= 2 ? ", it is not called again" : ""));
	if (++call_faults_ == CallFaults)
		Log("Game layer: too many calls failed, no function of the game is called any more");
	return false;
}

}
