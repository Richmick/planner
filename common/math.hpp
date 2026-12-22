#pragma once

#include <span>
#include <cstdint>
#include <utility>

namespace api
{
	template< std::size_t N >
	constexpr inline std::uint64_t fnv1a(std::span< const std::byte, N > data);
}

template< std::size_t N >
constexpr inline std::uint64_t api::fnv1a(std::span< const std::byte, N > data)
{
	if constexpr (sizeof(std::size_t) >= 8)
	{
		constexpr std::uint64_t fnv_prime = 1099511628211ULL;
		constexpr std::uint64_t fnv_offset_basis = 14695981039346656037ULL;
		uint64_t hash = fnv_offset_basis;
		for (std::byte c: data)
		{
			hash ^= static_cast< std::uint8_t >(c);
			hash *= fnv_prime;
		}
		return hash;
	}
	else
	{
		static_assert(sizeof(std::size_t) >= 4);
		constexpr std::uint64_t fnv_prime = 16777619U;
		constexpr std::uint64_t fnv_offset_basis = 2166136261U;
		uint64_t hash = fnv_offset_basis;
		for (std::byte c: data)
		{
			hash ^= static_cast< std::uint8_t >(c);
			hash *= fnv_prime;
		}
		return hash;
	}
}
