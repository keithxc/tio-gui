/* SPDX-License-Identifier: GPL-3.0-only */
/* Build as tio-plugin-lua against Lua 5.4. Kept beside the GUI and included in
 * the macOS bundle, dependency relocation and signing just like other helpers. */
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#define LUA_MEMORY_LIMIT (128u * 1024u * 1024u)
typedef struct { size_t used; } Budget;
static void *bounded_alloc(void *data, void *ptr, size_t old_size, size_t size)
{
    Budget *budget = data;
    if (!ptr) old_size = 0; /* Lua supplies a type tag for fresh allocations. */
    if (!size) { free(ptr); budget->used -= old_size; return NULL; }
    if (old_size > budget->used || size > LUA_MEMORY_LIMIT - (budget->used - old_size)) return NULL;
    void *result = realloc(ptr, size);
    if (result) budget->used = budget->used - old_size + size;
    return result;
}
static int execute(lua_State *state)
{
    char **argv = lua_touserdata(state, 1);
    luaL_openlibs(state);
    lua_createtable(state, 3, 0);
    for (int i = 0; i < 3; i++) { lua_pushstring(state, argv[i + 1]); lua_rawseti(state, -2, i); }
    lua_setglobal(state, "arg");
    if (luaL_loadfilex(state, argv[1], "t") != LUA_OK) return lua_error(state);
    lua_call(state, 0, 0); return 0;
}
int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    Budget budget = {0}; lua_State *state = lua_newstate(bounded_alloc, &budget);
    if (!state) return 1;
    lua_pushcfunction(state, execute); lua_pushlightuserdata(state, argv);
    int status = lua_pcall(state, 1, 0, 0);
    if (status != LUA_OK) {
        const char *error = lua_tostring(state, -1);
        fprintf(stderr, "%.2048s\n", error ? error : "Lua runtime failed");
    }
    lua_close(state); return status == LUA_OK ? 0 : 1;
}
