#include "Memory.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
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

Memory::Memory() : regions_(new Region[Regions]) {}

bool Memory::Known(const void *at, size_t size, Access wanted)
{
	if (!IsPointer(at, 1) || size > 0x10000000)
		return false;
	auto from = reinterpret_cast<uintptr_t>(at);
	const uintptr_t end = from + size;
	while (true) {
		Region &region = regions_[(from >> 16) % Regions];
		if (region.age != age_ || from < region.begin || from >= region.end) {
			MEMORY_BASIC_INFORMATION now{};
			if (!VirtualQuery(reinterpret_cast<const void *>(from), &now, sizeof(now)))
				return false;
			region.begin = reinterpret_cast<uintptr_t>(now.BaseAddress);
			region.end = region.begin + now.RegionSize;
			region.age = age_;
			region.access = 0;
			if (now.State == MEM_COMMIT && !(now.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
				if (now.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
					region.access |= Read_;
				if (now.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
					region.access |= Write_;
				if (now.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))
					region.access |= Run_;
			}
		}
		if (!(region.access & wanted))
			return false;
		if (end <= region.end)
			return true;
		from = region.end;
	}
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
