// SPDX-License-Identifier: MPL-2.0
// Box2D's dynamic_tree.c, built for MSVC compilers that lack __typeof__ in C
// (before Visual Studio 2022 17.9). Its B2_SWAP takes the type of what it
// swaps from __typeof__; here it swaps the same bytes through a buffer of
// their size instead. Everything else is upstream's file as it is.

#include "core.h"

#include <string.h>

#undef B2_SWAP
#define B2_SWAP( x, y )                                                                                                          \
	do                                                                                                                           \
	{                                                                                                                            \
		unsigned char saga_swap_bytes[sizeof( x ) == sizeof( y ) ? sizeof( x ) : -1];                                            \
		memcpy( saga_swap_bytes, &( x ), sizeof( x ) );                                                                          \
		memcpy( &( x ), &( y ), sizeof( x ) );                                                                                   \
		memcpy( &( y ), saga_swap_bytes, sizeof( x ) );                                                                          \
	}                                                                                                                            \
	while ( 0 )

#include "dynamic_tree.c"
