#pragma once

// Reads memory of the game that may not be there. Windows is asked about a page before it is touched, so that a wrong
// pointer does not raise an exception that the game would see, and a fault in spite of that (the page went away in
// between) is caught. What Windows said is remembered until Renew(), which whoever reads calls for every slice of work.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace Mira::Unreal {

class Memory {
public:
	Memory();
	void Renew() { ++age_; }

	bool Readable(const void *at, size_t size) { return Known(at, size, Read_); }
	bool Writable(const void *at, size_t size) { return Known(at, size, Write_); }
	bool Executable(const void *at, size_t size) { return Known(at, size, Run_); }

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
	struct Region {
		uintptr_t begin = 0, end = 0;
		uint32_t age = 0;
		uint8_t access = 0;
	};
	bool Known(const void *at, size_t size, Access wanted);

	static constexpr size_t Regions = 1024; // by the 64 KiB they begin with
	std::unique_ptr<Region[]> regions_;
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
