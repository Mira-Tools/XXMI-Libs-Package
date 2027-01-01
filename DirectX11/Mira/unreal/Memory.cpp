#include "Memory.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <psapi.h>

#include <algorithm>
#include <iterator>
#include <cstring>

namespace Mira::Unreal {

static int caught(DWORD code)
{
	return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR || code == EXCEPTION_GUARD_PAGE ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

bool CopyGuarded(void *to, const void *from, size_t size)
{
	__try {
		std::memcpy(to, from, size);
		return true;
	} __except (caught(GetExceptionCode())) {
		return false;
	}
}

Memory::Memory() : pages_(new Page[Pages]) {}

static uint8_t access_of(DWORD protection, uint8_t read, uint8_t write, uint8_t run)
{
	uint8_t out = 0;
	if (protection & (PAGE_GUARD | PAGE_NOACCESS))
		return out;
	if (protection & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
		out |= read;
	if (protection & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
		out |= write;
	if (protection & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
		out |= run;
	return out;
}

void Memory::Ahead(std::span<const void *const> places)
{
	PSAPI_WORKING_SET_EX_INFORMATION asked[256];
	size_t n = 0;
	const auto ask = [&] {
		if (n && K32QueryWorkingSetEx(GetCurrentProcess(), asked, DWORD(n * sizeof(asked[0]))))
			for (size_t i = 0; i < n; ++i)
				if (const auto &now = asked[i].VirtualAttributes; now.Valid) {
					const uintptr_t page = reinterpret_cast<uintptr_t>(asked[i].VirtualAddress) >> 12;
					pages_[page % Pages] = {page, age_, access_of(DWORD(now.Win32Protection), Read_, Write_, Run_)};
				}
		n = 0;
	};
	for (const void *const at : places) {
		const uintptr_t page = reinterpret_cast<uintptr_t>(at) >> 12;
		if (const Page &known = pages_[page % Pages]; known.age == age_ && known.number == page)
			continue;
		asked[n++].VirtualAddress = reinterpret_cast<void *>(page << 12);
		if (n == std::size(asked))
			ask();
	}
	ask();
}

// What can be done with a page. It is remembered with those around it that are in memory now.
uint8_t Memory::Ask(uintptr_t page)
{
	PSAPI_WORKING_SET_EX_INFORMATION around[Together];
	const uintptr_t first = page / Together * Together;
	for (size_t i = 0; i < Together; ++i)
		around[i].VirtualAddress = reinterpret_cast<void *>((first + i) << 12);
	if (K32QueryWorkingSetEx(GetCurrentProcess(), around, sizeof(around)))
		for (size_t i = 0; i < Together; ++i)
			if (const auto &now = around[i].VirtualAttributes; now.Valid)
				pages_[(first + i) % Pages] = {first + i, age_, access_of(DWORD(now.Win32Protection), Read_, Write_, Run_)};
	Page &known = pages_[page % Pages];
	if (known.age == age_ && known.number == page)
		return known.access;
	// Written out to the disk, or not there, or not to be touched. This read fails without an exception where it must not
	// be read, leaves a guard page as it is, and brings back what was written out.
	known = {page, age_, 0};
	uint8_t byte;
	SIZE_T size = 0;
	if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(page << 12), &byte, 1, &size) && size == 1) {
		around[0].VirtualAddress = reinterpret_cast<void *>(page << 12);
		known.access = K32QueryWorkingSetEx(GetCurrentProcess(), around, sizeof(around[0])) && around[0].VirtualAttributes.Valid ?
			access_of(DWORD(around[0].VirtualAttributes.Win32Protection), Read_, Write_, Run_) : uint8_t(Read_);
	}
	return known.access;
}

bool Memory::Known(const void *at, size_t size, Access wanted)
{
	if (!IsPointer(at, 1) || !size || size > 0x10000000)
		return false;
	const auto from = reinterpret_cast<uintptr_t>(at);
	for (uintptr_t page = from >> 12; page <= (from + size - 1) >> 12; ++page) {
		const Page &known = pages_[page % Pages];
		if (!((known.age == age_ && known.number == page ? known.access : Ask(page)) & wanted))
			return false;
	}
	return true;
}

bool Memory::Copy(void *to, const void *from, size_t size)
{
	return Known(from, size, Read_) && CopyGuarded(to, from, size);
}

bool Memory::Store(void *to, const void *from, size_t size)
{
	return Known(to, size, Write_) && CopyGuarded(to, from, size);
}

}
