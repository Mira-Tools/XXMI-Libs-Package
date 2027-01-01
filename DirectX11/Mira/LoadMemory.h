#pragma once

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <memory_resource>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

// Memory for what is only needed while the scripts are loaded: their text, lines and sections, which take more than
// what is made of them. It comes from Windows in blocks of its own and goes back whole. From the heap of the process
// it left holes among the commands and resources that stay, which the heap kept, and every piece took time to free.
// Any thread may take some.
namespace Mira {

class LoadMemory final : public std::pmr::memory_resource {
public:
	// Blocks, and everything in them, which end with this:
	class Blocks {
		friend LoadMemory;
		std::vector<void*> blocks;
	public:
		Blocks() = default;
		Blocks(Blocks &&other) noexcept : blocks(std::exchange(other.blocks, {})) {}
		Blocks &operator=(Blocks &&other) noexcept { std::swap(blocks, other.blocks); return *this; }
		~Blocks()
		{
			for (void *block : blocks)
				VirtualFree(block, 0, MEM_RELEASE);
		}
	};

	// All there is so far. Whatever is taken from now on is in new blocks.
	[[nodiscard]] Blocks Renew()
	{
		std::lock_guard lock(mutex);
		next = end = 0;
		step = SMALLEST;
		return std::exchange(blocks, {});
	}

private:
	static constexpr size_t SMALLEST = 64 * 1024, LARGEST = 1024 * 1024; // the steps Windows gives addresses in

	std::mutex mutex;
	Blocks blocks;
	uintptr_t next = 0, end = 0;
	size_t step = SMALLEST;

	uintptr_t Block(size_t bytes)
	{
		void *block = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
		if (!block)
			throw std::bad_alloc();
		blocks.blocks.push_back(block);
		return uintptr_t(block);
	}

	void *do_allocate(size_t bytes, size_t alignment) override
	{
		std::lock_guard lock(mutex);
		uintptr_t at = (next + alignment - 1) & ~(alignment - 1);
		if (at + bytes <= end) {
			next = at + bytes;
			return reinterpret_cast<void*>(at);
		}
		// One that would take most of a block gets its own, so that the rest of this one is still used:
		if (bytes > step / 4)
			return reinterpret_cast<void*>(Block(bytes));
		next = Block(step);
		end = next + step;
		step = std::min(step * 2, LARGEST);
		at = next;
		next += bytes;
		return reinterpret_cast<void*>(at);
	}
	void do_deallocate(void*, size_t, size_t) override {}
	bool do_is_equal(const std::pmr::memory_resource &other) const noexcept override { return this == &other; }
};

} // namespace Mira
