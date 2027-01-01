#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

// dynamic_cast, asked of the C++ runtime once per class. That walks the base classes and compares their names, and the
// parser and the optimiser ask what a command or a part of an expression is several times for every line.
//
// Every object of one class starts with the same pointer to virtual functions at the same base, and no object of
// another does. So where the cast leads from there is the same for all of them, and is remembered by that pointer.

// What is remembered about one class: the pointer in the upper 48 bits, the distance to the result below.
template <class To, class From>
To known_cast(From *from)
{
	static_assert(std::is_pointer_v<To> && std::is_polymorphic_v<From>);
	constexpr uint64_t NOT_ONE = 0x8000;
	static std::atomic<uint64_t> known[32]; // by pointer, one in the place of another

	if (!from)
		return nullptr;

	const uint64_t table = *reinterpret_cast<const uint64_t*>(from);
	std::atomic<uint64_t> &place = known[(table >> 3 ^ table >> 8) % std::size(known)];
	const uint64_t entry = place.load(std::memory_order_relaxed);
	if (entry >> 16 == table) {
		const uint64_t distance = entry & 0xffff;
		using Byte = std::conditional_t<std::is_const_v<From>, const char, char>;
		return distance == NOT_ONE ? nullptr : reinterpret_cast<To>(reinterpret_cast<Byte*>(from) + int16_t(distance));
	}

	const To to = dynamic_cast<To>(from);
	const ptrdiff_t distance = to ? reinterpret_cast<const char*>(to) - reinterpret_cast<const char*>(from) : 0;
	if (distance > INT16_MIN && distance <= INT16_MAX)
		place.store(table << 16 | (to ? uint16_t(distance) : NOT_ONE), std::memory_order_relaxed);
	return to;
}

// dynamic_pointer_cast in the same way.
template <class To, class From>
std::shared_ptr<To> known_pointer_cast(const std::shared_ptr<From> &from)
{
	To *const to = known_cast<To*>(from.get());
	return to ? std::shared_ptr<To>(from, to) : std::shared_ptr<To>();
}
