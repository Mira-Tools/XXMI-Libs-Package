#pragma once

// Reads memory of the game that may not be there. Windows is asked about a page before it is touched, so that a wrong
// pointer does not raise an exception that the game would see, and a fault in spite of that (the page went away in
// between) is caught. What Windows said is remembered until Renew(), which whoever reads calls for every slice of work.
//
// Pages are asked for, not regions: VirtualQuery goes through a region to its end, which takes milliseconds for a heap.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>

namespace Mira::Unreal {

class Memory {
public:
	Memory();
	void Renew() { ++age_; }

	bool Readable(const void *at, size_t size) { return Known(at, size, Read_); }
	bool Writable(const void *at, size_t size) { return Known(at, size, Write_); }
	bool Executable(const void *at, size_t size) { return Known(at, size, Run_); }

	// Asks about many places at once, which takes a tenth of the time of asking for one after the other.
	void Ahead(std::span<const void *const> places);

	// False, with `to` untouched or partly written, when any of it cannot be read.
	bool Copy(void *to, const void *from, size_t size);
	bool Store(void *to, const void *from, size_t size);

	template <class T> bool Get(const void *base, size_t offset, T &out)
	{
		static_assert(std::is_trivially_copyable_v<T>);
		return Copy(&out, static_cast<const uint8_t *>(base) + offset, sizeof(T));
	}
	// Zero when it cannot be read.
	template <class T> T At(const void *base, size_t offset = 0)
	{
		T out{};
		if (!base || !Get(base, offset, out))
			return T{};
		return out;
	}

private:
	enum Access : uint8_t { Read_ = 1, Write_ = 2, Run_ = 4 };
	struct Page {
		uintptr_t number = 0;
		uint32_t age = 0;
		uint8_t access = 0;
	};
	bool Known(const void *at, size_t size, Access wanted);
	uint8_t Ask(uintptr_t page);

	static constexpr size_t Pages = 4096, Together = 16; // asked for at once, as the next read is often nearby
	std::unique_ptr<Page[]> pages_;
	uint32_t age_ = 1;
};

// memcpy that returns false for a fault. Without asking first.
bool CopyGuarded(void *to, const void *from, size_t size);

// The lower half of the address space without its first 64 KiB, where pointers of a program are.
inline bool IsPointer(const void *p, size_t alignment = 8)
{
	const auto at = reinterpret_cast<uintptr_t>(p);
	return at >= 0x10000 && at < 0x7fffffff0000 && !(at & (alignment - 1));
}

}
