// The first step: two tables among the variables of the program.

#include "Discover.h"

#include <psapi.h>

#include <algorithm>
#include <bit>
#include <cstdarg>
#include <cstdio>

namespace Mira::Unreal {
namespace {

// The engine registers these before all others, and the list has not changed since 4.0.
constexpr std::string_view FirstNames[] = {"None", "ByteProperty", "IntProperty", "BoolProperty", "FloatProperty", "ObjectProperty", "NameProperty"};

// How names are stored, if this is the first block of them.
bool NamesIn(Memory &memory, const uint8_t *block, Layout &layout)
{
	uint8_t text[512];
	if (!memory.Copy(text, block, 32))
		return false;
	uint32_t none = 0;
	for (uint32_t at = 2; at <= 12 && !none; at += 2)
		if (!std::memcmp(text + at, "None", 4))
			none = at;
	if (!none || !memory.Copy(text, block, sizeof(text)))
		return false;
	for (const uint32_t stride : {2u, 4u, 8u})
		for (uint32_t header = 0; header + 2 <= none; header += 2)
			for (const uint32_t shift : {6u, 1u, 0u, 5u, 7u, 8u}) {
				const uint32_t mask = std::min(0xffffu >> shift, 0x3ffu);
				uint32_t at = 0;
				size_t matched = 0;
				for (const std::string_view name : FirstNames) {
					uint16_t head;
					std::memcpy(&head, text + at + header, sizeof(head));
					if ((head >> shift & mask) != name.size() || std::memcmp(text + at + none, name.data(), name.size()))
						break;
					at += uint32_t((none + name.size() + stride - 1) / stride * stride);
					++matched;
				}
				if (matched == std::size(FirstNames)) {
					layout.name_stride = stride;
					layout.name_header = header;
					layout.name_text = none;
					layout.name_length_shift = shift;
					layout.name_length_mask = mask;
					return true;
				}
			}
	return false;
}

// How the entries of the table of objects are laid out, if these are the pointers to its chunks.
bool ObjectsIn(Memory &memory, const Image &image, const uint8_t *slot, const void *chunks, Layout &layout)
{
	constexpr uint32_t Sample = 128, Head = 0x48;
	const auto *first = memory.At<const uint8_t *>(chunks);
	const uint8_t *front[3];
	if (!IsPointer(first) || image.Has(first) || !memory.Copy(front, first, sizeof(front)))
		return false;
	// Cheap to refuse: an object, which begins with its virtual functions, is in the first entry.
	if (std::none_of(std::begin(front), std::end(front), [&](const uint8_t *object) { return IsPointer(object) && !image.Has(object) && image.Has(memory.At<void *>(object)); }))
		return false;
	uint8_t items[Sample * 40];
	if (!memory.Copy(items, first, sizeof(items)))
		return false;
	const auto object_in = [&](uint32_t size, uint32_t place, uint32_t i) {
		const uint8_t *object;
		std::memcpy(&object, items + size_t(i) * size + place, sizeof(object));
		return object;
	};
	for (const uint32_t size : {24u, 16u, 32u, 40u})
		for (uint32_t place = 0; place + 8 <= size; place += 8) {
			// Every object knows its place in the table. That is the one number which is right in all of them.
			uint32_t objects = 0, right = (1u << Head / 4) - 1; // a bit for each four bytes
			bool good = true;
			for (uint32_t i = 0; i < Sample && good; ++i) {
				const uint8_t *object = object_in(size, place, i);
				uint8_t head[Head];
				if (!object)
					continue;
				good = IsPointer(object) && !image.Has(object) && memory.Copy(head, object, sizeof(head)) && image.Has(*reinterpret_cast<void *const *>(head));
				for (uint32_t at = 0; good && at < sizeof(head); at += 4)
					if (*reinterpret_cast<const uint32_t *>(head + at) != i)
						right &= ~(1u << at / 4);
				good = good && right;
				++objects;
			}
			if (!good || objects < Sample / 2 || !std::has_single_bit(right))
				continue;
			const auto index = uint32_t(std::countr_zero(right)) * 4;
			layout.item_size = size;
			layout.item_object = place;
			layout.object_index = index;

			// The next chunk tells how many are in one.
			uint32_t count_of_chunks = 1;
			while (count_of_chunks < 512 && IsPointer(memory.At<void *>(chunks, count_of_chunks * 8)))
				++count_of_chunks;
			layout.chunk_items = 65536;
			if (count_of_chunks > 1) {
				const auto *second = memory.At<const uint8_t *>(chunks, 8);
				uint32_t agreed = 0;
				for (uint32_t i = 0; i < Sample; ++i)
					if (const auto *object = memory.At<const uint8_t *>(second, size_t(i) * size + place)) {
						const uint32_t own = memory.At<uint32_t>(object, index);
						if (!agreed)
							agreed = own - i;
						else if (own - i != agreed)
							return false;
					}
				if (agreed && agreed != 65536 && (agreed & (agreed - 1)))
					return false;
				if (agreed)
					layout.chunk_items = agreed;
			}
			// And the number of objects is beside the pointer: the last one it counts is the last there is.
			const auto used = [&](uint32_t i) {
				const auto *chunk = memory.At<const uint8_t *>(chunks, i / layout.chunk_items * 8);
				return IsPointer(chunk) && IsPointer(memory.At<void *>(chunk, size_t(i % layout.chunk_items) * size + place));
			};
			for (const int32_t at : {0x14, 0x10, 0x18, 0x1c, 0x0c, 0x08, 0x20, 0x24, 0x28, 0x2c, -4, -8, -12, -16}) {
				const uint32_t n = memory.At<uint32_t>(slot + at);
				if (n <= (count_of_chunks - 1) * layout.chunk_items || n > count_of_chunks * layout.chunk_items || n < objects)
					continue;
				bool before = false, after = false;
				for (uint32_t i = n > 2048 ? n - 2048 : 0; i < n && !before; ++i)
					before = used(i);
				// New ones may have come since the number was read.
				const uint32_t end = std::max(memory.At<uint32_t>(slot + at), n);
				for (uint32_t i = end + 64; i < end + 1024 && i < count_of_chunks * layout.chunk_items && !after; ++i)
					after = used(i);
				if (before && !after) {
					layout.objects_count = at;
					return true;
				}
			}
			return false;
		}
	return false;
}

// The engine declares the numbers of its threads next to each other. Which window belongs to the thread was looked at before.
bool IsThreadSpot(Memory &memory, const uint8_t *at, uint32_t thread)
{
	if (memory.At<uint32_t>(at) != thread)
		return false;
	for (int beside = -64; beside <= 64; beside += 4) {
		const uint32_t other = memory.At<uint32_t>(at + beside);
		if (!other || other == thread || other & 3 || other > 0x100000)
			continue;
		const HANDLE handle = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, other);
		if (!handle)
			continue;
		const bool ours = GetProcessIdOfThread(handle) == GetCurrentProcessId();
		CloseHandle(handle);
		if (ours)
			return true;
	}
	return false;
}

}

Image Image::OfProgram()
{
	MODULEINFO info{};
	const HMODULE module = GetModuleHandleW(nullptr);
	return GetModuleInformation(GetCurrentProcess(), module, &info, sizeof(info)) ? Image{static_cast<const uint8_t *>(info.lpBaseOfDll), info.SizeOfImage} : Image{};
}

void Findings::Say(const char *format, ...)
{
	char text[512];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	lines.emplace_back(text);
}

bool FindTables(Memory &memory, const Image &image, uint32_t thread, const Spots &hint, const Rest &rest, Findings &say, Discovery &out)
{
	const auto names_at = [&](uint32_t spot) {
		const auto *block = memory.At<const uint8_t *>(image.begin + spot);
		if (!IsPointer(block, 2) || !NamesIn(memory, block, out.layout))
			return false;
		out.symbols.name_blocks = reinterpret_cast<uint8_t *const *>(image.begin + spot);
		out.spots.names = spot;
		return true;
	};
	const auto objects_at = [&](uint32_t spot) {
		const void *chunks = memory.At<const void *>(image.begin + spot);
		if (!IsPointer(chunks) || !ObjectsIn(memory, image, image.begin + spot, chunks, out.layout))
			return false;
		out.symbols.objects = reinterpret_cast<uint8_t *const *const *>(image.begin + spot);
		out.spots.objects = spot;
		return true;
	};
	const auto thread_at = [&](uint32_t spot) {
		out.thread = IsThreadSpot(memory, image.begin + spot, thread);
		if (out.thread)
			out.spots.thread = spot;
		return out.thread;
	};
	if (hint.names && hint.names + 8 <= image.size)
		names_at(hint.names);
	if (hint.objects && hint.objects + 8 <= image.size)
		objects_at(hint.objects);
	if (hint.thread && hint.thread + 4 <= image.size)
		thread_at(hint.thread);
	const auto complete = [&] { return out.symbols.name_blocks && out.symbols.objects && out.thread; };
	const bool remembered = complete();

	// There are millions of variables that point somewhere, and nearly all of them can be refused after a look or two. So
	// they are followed side by side: where the variables point, where that points, and so on.
	size_t looked_at = 0;
	std::vector<uint8_t> copy(0x10000);
	std::vector<uint32_t> spots, next_spots;
	std::vector<const void *> places, next_places;
	const auto outside = [&](const void *p) { return IsPointer(p) && !image.Has(p); };
	const auto follow = [&](size_t length, auto &&look) { // what `look` returns for the bytes there is followed in turn
		memory.Ahead(places);
		next_spots.clear();
		next_places.clear();
		for (size_t i = 0; i < places.size(); ++i) {
			char bytes[24];
			if (memory.Copy(bytes, places[i], length))
				look(spots[i], bytes);
		}
		spots.swap(next_spots);
		places.swap(next_places);
	};
	const auto keep = [&](uint32_t spot, const char *bytes) {
		const void *p;
		std::memcpy(&p, bytes, sizeof(p));
		if (!outside(p))
			return;
		next_spots.push_back(spot);
		next_places.push_back(p);
	};
	const auto some = [&] {
		// A block of names begins with the first of them, and a list of chunks with a chunk,
		follow(16, [&](uint32_t spot, const char *bytes) {
			if (!out.symbols.name_blocks && std::string_view(bytes, 16).find("None") != std::string_view::npos)
				names_at(spot);
			if (!out.symbols.objects)
				keep(spot, bytes);
		});
		// that with an object in one of its first places,
		follow(24, [&](uint32_t spot, const char *bytes) {
			for (int i = 0; i < 24; i += 8)
				keep(spot, bytes + i);
		});
		// and that with its virtual functions.
		follow(8, [&](uint32_t spot, const char *bytes) {
			const void *p;
			std::memcpy(&p, bytes, sizeof(p));
			if (!out.symbols.objects && image.Has(p))
				objects_at(spot);
		});
		spots.clear();
		places.clear();
	};
	const auto variables = [&](const uint8_t *from, size_t size) {
		if (!memory.Copy(copy.data(), from, size))
			return;
		looked_at += size;
		for (size_t i = 0; i + 8 <= size; i += 8) {
			uint64_t value;
			std::memcpy(&value, copy.data() + i, sizeof(value));
			const auto spot = uint32_t(from + i - image.begin);
			if (!out.thread && uint32_t(value) == thread)
				thread_at(spot);
			if (!out.thread && uint32_t(value >> 32) == thread)
				thread_at(spot + 4);
			if (const auto *pointer = reinterpret_cast<const void *>(value); outside(pointer)) {
				spots.push_back(spot);
				places.push_back(pointer);
				if (spots.size() == 1024)
					some();
			}
		}
		some();
	};
	// Variables are what can be written and not executed; WRITECOPY is a page that nobody wrote to yet. Only when they are
	// not there, what can be both, as some programs are loaded.
	for (const bool both : {false, true}) {
		unsigned steps = 0;
		for (const uint8_t *at = image.begin; !complete() && at < image.begin + image.size;) {
			MEMORY_BASIC_INFORMATION region{};
			if (!VirtualQuery(at, &region, sizeof(region)))
				break;
			const uint8_t *const end = std::min(static_cast<const uint8_t *>(region.BaseAddress) + region.RegionSize, image.begin + image.size);
			const DWORD wanted = both ? PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY : PAGE_READWRITE | PAGE_WRITECOPY;
			if (region.State == MEM_COMMIT && !(region.Protect & PAGE_GUARD) && region.Protect & wanted)
				for (const uint8_t *from = at; from < end && !complete(); from += copy.size()) {
					rest();
					if (!(steps++ & 31))
						memory.Renew();
					variables(from, std::min(copy.size(), size_t(end - from)));
				}
			at = end;
		}
		if (out.symbols.name_blocks && out.symbols.objects)
			break;
	}
	say.Say("program: %zu MB, looked through %zu KB of its variables%s", image.size >> 20, looked_at >> 10, remembered ? ", as everything was where it was the last time" : "");
	if (out.symbols.name_blocks)
		say.Say("names: +%#x, entries of %u with the text at %u and the length above bit %u", out.spots.names, out.layout.name_stride, out.layout.name_text, out.layout.name_length_shift);
	if (out.symbols.objects)
		say.Say("objects: +%#x, %u in a chunk, %u bytes each, number of them at %+d, %d now", out.spots.objects, out.layout.chunk_items, out.layout.item_size, out.layout.objects_count,
			memory.At<int32_t>(image.begin + out.spots.objects + out.layout.objects_count));
	if (out.thread)
		say.Say("game thread: %u, which the program has at +%#x with the numbers of others beside it", thread, out.spots.thread);
	else
		say.Say("game thread: the window belongs to %u, which the program does not name as one of its own", thread);
	if (!out.symbols.name_blocks)
		return say.Stop("the table of names");
	return out.symbols.objects || say.Stop("the table of objects");
}

}
