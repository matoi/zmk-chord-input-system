/* Host adapter-test stub for <zephyr/sys/util.h> */
#pragma once

#include <stddef.h>

#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#define BUILD_ASSERT(expr, msg) _Static_assert((expr), msg)

#define _CDIS_DEBRACKET(...) __VA_ARGS__

#define _CDIS_COND_1_1(_if_1, _else) _CDIS_DEBRACKET _if_1
#define _CDIS_COND_1_0(_if_1, _else) _CDIS_DEBRACKET _else
#define _CDIS_COND_1_PASTE(flag, _if_1, _else) _CDIS_COND_1_##flag(_if_1, _else)
#define _CDIS_COND_1_EXPAND(flag, _if_1, _else) _CDIS_COND_1_PASTE(flag, _if_1, _else)
#define COND_CODE_1(_flag, _if_1_code, _else_code) \
    _CDIS_COND_1_EXPAND(_flag, _if_1_code, _else_code)

#define _CDIS_LISTIFY_0(F, sep, ...)
#define _CDIS_LISTIFY_1(F, sep, ...) F(0, __VA_ARGS__)
#define _CDIS_LISTIFY_2(F, sep, ...) _CDIS_LISTIFY_1(F, sep, __VA_ARGS__) _CDIS_DEBRACKET sep F(1, __VA_ARGS__)
#define _CDIS_LISTIFY_3(F, sep, ...) _CDIS_LISTIFY_2(F, sep, __VA_ARGS__) _CDIS_DEBRACKET sep F(2, __VA_ARGS__)
#define _CDIS_LISTIFY_4(F, sep, ...) _CDIS_LISTIFY_3(F, sep, __VA_ARGS__) _CDIS_DEBRACKET sep F(3, __VA_ARGS__)
#define _CDIS_LISTIFY_5(F, sep, ...) _CDIS_LISTIFY_4(F, sep, __VA_ARGS__) _CDIS_DEBRACKET sep F(4, __VA_ARGS__)
#define _CDIS_LISTIFY_PASTE(len, F, sep, ...) _CDIS_LISTIFY_##len(F, sep, __VA_ARGS__)
#define _CDIS_LISTIFY_EXPAND(len, F, sep, ...) _CDIS_LISTIFY_PASTE(len, F, sep, __VA_ARGS__)
#define LISTIFY(len, F, sep, ...) _CDIS_LISTIFY_EXPAND(len, F, sep, __VA_ARGS__)
