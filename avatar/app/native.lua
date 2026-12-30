-- libpingo (avatar/native/pingo.h) through LuaJIT's FFI. The worker thread and
-- the interface each load it; the system gives both the same library, so
-- pingo_cancel() from the interface reaches a reply in progress.
local ffi = require("ffi")

ffi.cdef [[
typedef struct Pingo Pingo;
int pingo_abi(void);
Pingo *pingo_open(const char *path, const char *system, uint32_t threads, char *err, size_t err_cap);
int pingo_ask(Pingo *p, uint32_t request, const char *text, size_t len, uint32_t timeout_ms, char *out, size_t out_cap);
void pingo_cancel(uint32_t request);
int pingo_stage(void);
const char *pingo_error(const Pingo *p);
void pingo_close(Pingo *p);
]]

local native = { ABI = 1 }

native.status = { [0] = "ok", "cancelled", "timeout", "too_long", "failed" }

function native.load(path)
  local ok, lib = pcall(ffi.load, path)
  if not ok then return nil, tostring(lib) end
  local found, abi = pcall(function() return lib.pingo_abi() end)
  if not found or abi ~= native.ABI then return nil, "libpingo é de outra versão; rode make avatar" end
  return lib
end

return native
