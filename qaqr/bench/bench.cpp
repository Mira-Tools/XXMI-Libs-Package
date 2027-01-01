// Offline bench for the runtime: drives a real DLL on a WARP device on a desktop of its own.
//   bench.exe <mode> key=value...      with the DLL, d3dx.ini and scripts next to bench.exe
// Modes: load (config load and F10 reloads), frame (timed frames), check (state digests for comparing two DLLs),
// session (many shaders and buffers, as a game leaves them behind), native (frames without the DLL),
// control (what requests over the control pipe cost the frames they are answered in).
// Nothing here prints anything read from the scripts: only counts, times and function names of the DLL itself.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <dbghelp.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "scene.h"

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

static const GUID IID_Unwrapped = { 0x7f2c9a11, 0x3b4e, 0x4d6a, { 0x81, 0x2f, 0x5e, 0x9c, 0xd3, 0x7a, 0x1b, 0x42 } };

static void check(HRESULT hr, const char *what)
{
	if (SUCCEEDED(hr)) return;
	char text[200];
	sprintf_s(text, "%s HRESULT=0x%08x", what, (unsigned)hr);
	throw std::runtime_error(text);
}
static void require(bool ok, const std::string &what) { if (!ok) throw std::runtime_error(what); }

// ---------------------------------------------------------------- options

static std::map<std::string, std::string> options;
static int opt(const char *name, int def) { auto i = options.find(name); return i == options.end() ? def : atoi(i->second.c_str()); }
static std::string opts(const char *name, const char *def = "") { auto i = options.find(name); return i == options.end() ? def : i->second; }

// ---------------------------------------------------------------- patches

static std::atomic<bool> f10_down;
static std::atomic<int> key_calls;
static int key_down = -1;
static SHORT WINAPI FakeGetAsyncKeyState(int vk)
{
	key_calls++;
	return ((vk == VK_F10 && f10_down) || vk == key_down) ? (SHORT)0x8000 : 0;
}
static bool real_keys;
static decltype(&GetAsyncKeyState) RealGetAsyncKeyState;
static SHORT WINAPI CountedGetAsyncKeyState(int vk)
{
	key_calls++;
	SHORT real = RealGetAsyncKeyState(vk);
	return ((vk == VK_F10 && f10_down) || vk == key_down) ? (SHORT)0x8000 : (SHORT)(real & 0x7fff);
}

static LARGE_INTEGER fake_clock, clock_rate;
static bool use_fake_clock;
static LONGLONG clock_offset; // Lets the scripts' clock pass their start up messages
static ULONGLONG WINAPI FakeTickCount64() { return use_fake_clock ? (ULONGLONG)(fake_clock.QuadPart * 1000 / clock_rate.QuadPart) : GetTickCount64(); }
static DWORD WINAPI FakeTickCount() { return (DWORD)FakeTickCount64(); }
static BOOL WINAPI FakeQueryPerformanceCounter(LARGE_INTEGER *t)
{
	if (use_fake_clock) { *t = fake_clock; return TRUE; }
	BOOL ok = QueryPerformanceCounter(t);
	t->QuadPart += clock_offset;
	return ok;
}

static void *PatchImport(HMODULE module, const char *dll, const char *fn, void *replacement)
{
	BYTE *base = (BYTE*)module;
	auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
	auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++) {
		if (_stricmp((char*)(base + imp->Name), dll)) continue;
		auto thunk = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
		auto orig = (IMAGE_THUNK_DATA*)(base + imp->OriginalFirstThunk);
		for (; orig->u1.AddressOfData; orig++, thunk++) {
			if (IMAGE_SNAP_BY_ORDINAL(orig->u1.Ordinal)) continue;
			if (strcmp((char*)((IMAGE_IMPORT_BY_NAME*)(base + orig->u1.AddressOfData))->Name, fn)) continue;
			void *old_fn = (void*)thunk->u1.Function;
			DWORD old;
			VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
			thunk->u1.Function = (ULONG_PTR)replacement;
			VirtualProtect(&thunk->u1.Function, sizeof(void*), old, &old);
			return old_fn;
		}
	}
	return nullptr;
}

// Blocks of one reload still there some reloads later, by who allocated them.
struct LeakTracer {
	static constexpr int DEPTH = 40;
	struct Block { void *stack[DEPTH]; USHORT frames; SIZE_T size; };
	static inline SRWLOCK lock = SRWLOCK_INIT;
	static inline std::unordered_map<void*, Block> blocks;
	static inline bool on = false, tracing = false;
	static inline decltype(&HeapAlloc) alloc; static inline decltype(&HeapReAlloc) realloc; static inline decltype(&HeapFree) free;

	static void Add(void *p, SIZE_T size)
	{
		if (!p || !on) return;
		Block b; b.size = size;
		b.frames = RtlCaptureStackBackTrace(3, DEPTH, b.stack, nullptr);
		AcquireSRWLockExclusive(&lock); blocks[p] = b; ReleaseSRWLockExclusive(&lock);
	}
	// short=1: those that are freed within the reload instead
	static inline bool brief = false;
	static inline std::unordered_map<void*, size_t> counts;
	static inline std::map<std::vector<void*>, std::pair<size_t, size_t>> gone;
	static void Remove(void *p)
	{
		if (!p || !tracing) return;
		AcquireSRWLockExclusive(&lock);
		auto i = blocks.find(p);
		if (i != blocks.end()) {
			if (brief && on) { auto &g = gone[std::vector<void*>(i->second.stack, i->second.stack + std::min<int>(i->second.frames, 9))]; g.first++; g.second += i->second.size; }
			blocks.erase(i);
		}
		ReleaseSRWLockExclusive(&lock);
	}
	static LPVOID WINAPI Alloc(HANDLE heap, DWORD flags, SIZE_T size) { void *p = alloc(heap, flags, size); Add(p, size); return p; }
	static LPVOID WINAPI ReAlloc(HANDLE heap, DWORD flags, LPVOID old, SIZE_T size) { Remove(old); void *p = realloc(heap, flags, old, size); Add(p, size); return p; }
	static BOOL WINAPI Free(HANDLE heap, DWORD flags, LPVOID p) { Remove(p); return free(heap, flags, p); }

	// The imports of every module but the bench, as what is left behind may belong to D3D:
	static void Hook()
	{
		static const wchar_t *skip[] = { L"ntdll.dll", L"kernel32.dll", L"kernelbase.dll", L"dbghelp.dll" };
		HMODULE modules[512]; DWORD size = 0;
		EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &size);
		auto heap = GetModuleHandleW(L"kernel32.dll");
		alloc = (decltype(alloc))GetProcAddress(heap, "HeapAlloc"); realloc = (decltype(realloc))GetProcAddress(heap, "HeapReAlloc"); free = (decltype(free))GetProcAddress(heap, "HeapFree");
		for (DWORD i = 1; i < size / sizeof(HMODULE); i++) {
			wchar_t path[MAX_PATH]; GetModuleFileNameW(modules[i], path, MAX_PATH);
			const wchar_t *name = wcsrchr(path, L'\\') + 1;
			if (std::any_of(std::begin(skip), std::end(skip), [&](auto s) { return !_wcsicmp(s, name); })) continue;
			for (auto from : { "kernel32.dll", "api-ms-win-core-heap-l1-1-0.dll", "api-ms-win-core-heap-l1-2-0.dll" }) {
				PatchImport(modules[i], from, "HeapAlloc", (void*)Alloc);
				PatchImport(modules[i], from, "HeapReAlloc", (void*)ReAlloc);
				PatchImport(modules[i], from, "HeapFree", (void*)Free);
			}
		}
		tracing = true;
	}
	static void Report(HMODULE dll, int top)
	{
		tracing = on = false;
		HANDLE process = GetCurrentProcess();
		SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
		wchar_t dir[MAX_PATH]; GetCurrentDirectoryW(MAX_PATH, dir);
		SymInitializeW(process, dir, TRUE);
		struct Sum { size_t count = 0, bytes = 0; };
		std::map<std::string, Sum> sums;
		size_t total = 0, n = 0;
		if (brief) {
			blocks.clear();
			char *fake = nullptr;
			for (auto &[stack, sum] : gone) { Block b = {}; b.frames = (USHORT)stack.size(); std::copy(stack.begin(), stack.end(), b.stack); b.size = sum.second; blocks[fake += 16] = b; counts[fake] = sum.first; }
		}
		MODULEINFO ours = {}; GetModuleInformation(process, dll, &ours, sizeof(ours));
		for (auto &[p, b] : blocks) {
			std::string key; int named = 0;
			for (int i = 0; i < b.frames && named < opt("depth", 5); i++) {
				if ((BYTE*)b.stack[i] < (BYTE*)ours.lpBaseOfDll || (BYTE*)b.stack[i] >= (BYTE*)ours.lpBaseOfDll + ours.SizeOfImage) {
					HMODULE module; wchar_t path[MAX_PATH] = L"?";
					if (!named && key.empty() && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)b.stack[i], &module)) {
						GetModuleFileNameW(module, path, MAX_PATH);
						key = "[" + fs::path(path).filename().string() + "] ";
					}
					continue;
				}
				alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512];
				auto info = (SYMBOL_INFO*)buffer; info->SizeOfStruct = sizeof(SYMBOL_INFO); info->MaxNameLen = 500;
				DWORD64 off; DWORD col; IMAGEHLP_LINE64 line = { sizeof(line) };
				if (!SymFromAddr(process, (DWORD64)b.stack[i], &off, info)) continue;
				std::string name(info->Name);
				if (name.rfind("std::", 0) == 0 || name.find("malloc") != name.npos || name.find("operator new") != name.npos) continue;
				key += (named++ ? " < " : "") + name.substr(0, 70);
				if (SymGetLineFromAddr64(process, (DWORD64)b.stack[i], &col, &line)) key += ":" + std::to_string(line.LineNumber);
			}
			const size_t times = brief ? counts[p] : 1;
			auto &sum = sums[key]; sum.count += times; sum.bytes += b.size; total += b.size; n += times;
		}
		printf(brief ? "freed within the reload: %zu blocks, %.1f KB\n" : "left of the reload: %zu blocks, %.1f KB\n", n, total / 1024.0);
		std::vector<std::pair<std::string, Sum>> list(sums.begin(), sums.end());
		const bool by_count = opt("bycount", 0) != 0;
		std::sort(list.begin(), list.end(), [&](auto &a, auto &b) { return by_count ? a.second.count > b.second.count : a.second.bytes > b.second.bytes; });
		for (size_t i = 0; i < list.size() && i < (size_t)top; i++) printf("  %8.1f KB in %6zu  %s\n", list[i].second.bytes / 1024.0, list[i].second.count, list[i].first.c_str());
	}
};

template <typename Fn>
static Fn PatchVtable(void *object, int slot, Fn replacement)
{
	void **vtable = *(void***)object;
	Fn old_fn = (Fn)vtable[slot];
	if (old_fn == replacement) return nullptr;
	DWORD old;
	VirtualProtect(&vtable[slot], sizeof(void*), PAGE_READWRITE, &old);
	vtable[slot] = (void*)replacement;
	VirtualProtect(&vtable[slot], sizeof(void*), old, &old);
	return old_fn;
}

// The DLL leaves the Microsoft software adapter alone, as D2D uses it. The bench runs on it, so it is given another name:
static HRESULT (STDMETHODCALLTYPE *RealAdapterGetDesc)(IDXGIAdapter*, DXGI_ADAPTER_DESC*);
static HRESULT STDMETHODCALLTYPE FakeAdapterGetDesc(IDXGIAdapter *adapter, DXGI_ADAPTER_DESC *desc)
{
	HRESULT hr = RealAdapterGetDesc(adapter, desc);
	if (SUCCEEDED(hr) && desc->VendorId == 0x1414) { desc->VendorId = 0x10de; desc->DeviceId = 0x2c02; }
	return hr;
}

// ---------------------------------------------------------------- timing

static double Ms(LONGLONG ticks) { return ticks * 1000.0 / clock_rate.QuadPart; }
static LONGLONG Now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

static double Median(std::vector<double> v) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[v.size() / 2]; }
static double Quantile(std::vector<double> v, double q) { if (v.empty()) return 0; std::sort(v.begin(), v.end()); return v[(size_t)((v.size() - 1) * q)]; }

struct Memory { double private_mb, working_mb, peak_private_mb, heap_mb; };
static Memory ReadMemory()
{
	PROCESS_MEMORY_COUNTERS_EX m = { sizeof(m) };
	GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof(m));
	// Bytes in use in the process heap, which the static CRT of the DLL allocates from:
	HEAP_SUMMARY s = { sizeof(s) };
	HeapSummary(GetProcessHeap(), 0, &s);
	return { m.PrivateUsage / 1048576.0, m.WorkingSetSize / 1048576.0, m.PeakPagefileUsage / 1048576.0, s.cbAllocated / 1048576.0 };
}

// ---------------------------------------------------------------- sampler

struct Sampler {
	static const int DEPTH = 48;
	struct Sample { DWORD64 pc[DEPTH]; int n; };
	std::vector<Sample> samples;
	size_t used = 0;
	std::atomic<bool> on{ false }, quit{ false };
	HANDLE target = nullptr;
	std::thread thread;

	void Start()
	{
		samples.resize(120000);
		DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &target, 0, FALSE, DUPLICATE_SAME_ACCESS);
		thread = std::thread([this] {
			SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
			HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
			while (!quit) {
				LARGE_INTEGER due; due.QuadPart = -5000; // 0.5 ms
				SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
				WaitForSingleObject(timer, INFINITE);
				if (on && used < samples.size()) Take(samples[used++]);
			}
			CloseHandle(timer);
		});
	}
	void Take(Sample &s)
	{
		s.n = 0;
		if (SuspendThread(target) == (DWORD)-1) return;
		alignas(16) CONTEXT c;
		c.ContextFlags = CONTEXT_FULL;
		if (GetThreadContext(target, &c)) {
			while (s.n < DEPTH && c.Rip) {
				s.pc[s.n++] = c.Rip;
				DWORD64 base;
				RUNTIME_FUNCTION *f = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
				if (!f) {
					if (s.n > 1) break;
					c.Rip = *(DWORD64*)c.Rsp; c.Rsp += 8;
					continue;
				}
				void *handler; DWORD64 frame;
				RtlVirtualUnwind(0, base, c.Rip, f, &c, &handler, &frame, nullptr);
			}
		}
		ResumeThread(target);
	}
	void Stop() { quit = true; thread.join(); }

	void Report(HMODULE dll, int top)
	{
		HANDLE process = GetCurrentProcess();
		SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
		wchar_t dir[MAX_PATH]; GetModuleFileNameW(nullptr, dir, MAX_PATH); *wcsrchr(dir, L'\\') = 0;
		SymInitializeW(process, dir, TRUE);
		std::map<DWORD64, std::string> names;
		auto name = [&](DWORD64 pc) -> const std::string& {
			auto i = names.find(pc);
			if (i != names.end()) return i->second;
			char buffer[sizeof(SYMBOL_INFO) + 1024] = {};
			auto info = (SYMBOL_INFO*)buffer; info->SizeOfStruct = sizeof(SYMBOL_INFO); info->MaxNameLen = 1000;
			HMODULE module = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)pc, &module);
			std::string text;
			DWORD64 off;
			char path[MAX_PATH] = "?";
			if (module) GetModuleFileNameA(module, path, MAX_PATH);
			std::string file = fs::path(path).filename().string();
			if (module == dll) {
				text = SymFromAddr(process, pc, &off, info) ? std::string(info->Name).substr(0, 150) : "dll!?";
			} else {
				// The export table is all there is for the system's modules:
				text = file + "!" + (SymFromAddr(process, pc, &off, info) ? std::string(info->Name).substr(0, 60) : "?");
			}
			return names.emplace(pc, text).first->second;
		};
		std::map<std::string, unsigned> self, inclusive, module_self, owner;
		// under=<part of a name>: who calls that, by the DLL's functions above it
		const std::string under = opts("under", "");
		std::map<std::string, unsigned> callers;
		unsigned total = 0;
		for (size_t i = 0; i < used; i++) {
			auto &s = samples[i];
			if (!s.n) continue;
			total++;
			if (!under.empty()) {
				int at = -1;
				for (int k = s.n; k--;) if (name(k ? s.pc[k] - 1 : s.pc[k]).find(under) != std::string::npos) { at = k; break; }
				if (at >= 0) {
					std::string path; int named = 0;
					for (int k = at + 1; k < s.n && named < opt("depth", 6); k++) {
						const std::string &n = name(s.pc[k] - 1);
						if (n.find('!') != std::string::npos || n.rfind("std::", 0) == 0) continue;
						path += (named++ ? " < " : "") + n.substr(0, 60);
					}
					callers[path]++;
				}
			}
			self[name(s.pc[0])]++;
			std::map<std::string, bool> seen;
			bool owned = false;
			for (int k = 0; k < s.n; k++) {
				const std::string &n = name(k ? s.pc[k] - 1 : s.pc[k]);
				if (!seen.emplace(n, true).second) continue;
				if (n.find('!') == std::string::npos || !k) inclusive[n]++;
				// The DLL's own function the time belongs to, calls into the system included:
				if (!owned && n.find('!') == std::string::npos) { owner[n]++; owned = true; }
			}
			HMODULE module = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)s.pc[0], &module);
			char path[MAX_PATH] = "?";
			if (module) GetModuleFileNameA(module, path, MAX_PATH);
			module_self[module == dll ? "(the DLL)" : fs::path(path).filename().string()]++;
		}
		auto print = [&](const char *title, std::map<std::string, unsigned> &table, int count) {
			std::vector<std::pair<unsigned, std::string>> rows;
			for (auto &r : table) rows.push_back({ r.second, r.first });
			std::sort(rows.rbegin(), rows.rend());
			printf("-- %s (%u samples)\n", title, total);
			for (int i = 0; i < count && i < (int)rows.size(); i++) printf("%6.2f%%  %s\n", rows[i].first * 100.0 / total, rows[i].second.c_str());
		};
		if (!under.empty()) { print(("callers of " + under).c_str(), callers, top); return; }
		print("module, self", module_self, 12);
		print("owner: DLL function with the system calls it makes", owner, top);
		print("self", self, top);
		print("inclusive", inclusive, top);
	}
};
static Sampler sampler;

// ---------------------------------------------------------------- digest

// The calls that reach the real context, with the state they are made in. Pointers are named in the order they are first seen.
struct Digest {
	FILE *out = nullptr;
	int frame = 0, call = 0;
	bool active = false;
	std::unordered_map<void*, int> ids;
	std::unordered_map<ID3D11View*, std::pair<int, uint32_t>> views;
	struct Mapped { void *data; UINT size; };
	std::unordered_map<ID3D11Resource*, Mapped> mapped;
	std::unordered_map<ID3D11Resource*, uint32_t> contents;
	std::map<std::string, unsigned> counts;
	ComPtr<ID3D11Device> device;

	int Id(IUnknown *p)
	{
		if (!p) return 0;
		auto i = ids.find(p);
		if (i != ids.end()) return i->second;
		p->AddRef(); // Kept, so that the address is not used again
		int id = (int)ids.size() + 1;
		ids[p] = id;
		return id;
	}
	static uint32_t Crc(uint32_t h, const void *p, size_t n) { return crc32c_append(h, (const uint8_t*)p, n); }
	template <typename T> static uint32_t Add(uint32_t h, const T &v) { return Crc(h, &v, sizeof(v)); }

	uint32_t DescOf(ID3D11View *v)
	{
		ComPtr<ID3D11ShaderResourceView> s; ComPtr<ID3D11UnorderedAccessView> u; ComPtr<ID3D11RenderTargetView> r; ComPtr<ID3D11DepthStencilView> d;
		if (SUCCEEDED(v->QueryInterface(IID_PPV_ARGS(&s)))) { D3D11_SHADER_RESOURCE_VIEW_DESC x = {}; s->GetDesc(&x); return Add(1, x); }
		if (SUCCEEDED(v->QueryInterface(IID_PPV_ARGS(&u)))) { D3D11_UNORDERED_ACCESS_VIEW_DESC x = {}; u->GetDesc(&x); return Add(2, x); }
		if (SUCCEEDED(v->QueryInterface(IID_PPV_ARGS(&r)))) { D3D11_RENDER_TARGET_VIEW_DESC x = {}; r->GetDesc(&x); return Add(3, x); }
		if (SUCCEEDED(v->QueryInterface(IID_PPV_ARGS(&d)))) { D3D11_DEPTH_STENCIL_VIEW_DESC x = {}; d->GetDesc(&x); return Add(4, x); }
		return 5;
	}
	uint32_t View(uint32_t h, unsigned slot, ID3D11View *v)
	{
		if (!v) return h;
		auto i = views.find(v);
		if (i == views.end()) {
			v->AddRef();
			ComPtr<ID3D11Resource> res;
			v->GetResource(&res);
			i = views.emplace(v, std::make_pair(Id(res.Get()), DescOf(v))).first;
		}
		h = Add(h, slot); h = Add(h, i->second.first); h = Add(h, i->second.second);
		ComPtr<ID3D11Resource> res;
		v->GetResource(&res);
		auto c = contents.find(res.Get());
		if (c != contents.end()) h = Add(h, c->second);
		v->Release();
		return h;
	}
	uint32_t Ptr(uint32_t h, unsigned slot, IUnknown *p)
	{
		if (!p) return h;
		h = Add(h, slot); h = Add(h, Id(p));
		p->Release();
		return h;
	}
	template <typename GetSrv, typename GetCb>
	uint32_t Stage(ID3D11DeviceContext1 *c, GetSrv srv, GetCb cb)
	{
		ID3D11ShaderResourceView *t[128] = {};
		(c->*srv)(0, 128, t);
		uint32_t h = 0;
		for (unsigned i = 0; i < 128; i++) h = View(h, i, t[i]);
		ID3D11Buffer *b[14] = {}; UINT first[14] = {}, count[14] = {};
		(c->*cb)(0, 14, b, first, count);
		for (unsigned i = 0; i < 14; i++) if (b[i]) { h = Add(h, first[i]); h = Add(h, count[i]); h = Ptr(h, i + 200, b[i]); }
		return h;
	}
	void State(ID3D11DeviceContext1 *c, const char *what, std::initializer_list<int> args, bool compute)
	{
		counts[what]++;
		uint32_t ia = 0, vs = 0, ps = 0, om = 0, rs = 0, cs = 0;
		if (compute) {
			ID3D11ComputeShader *s = nullptr; UINT n = 0;
			c->CSGetShader(&s, nullptr, &n);
			cs = Stage(c, &ID3D11DeviceContext1::CSGetShaderResources, &ID3D11DeviceContext1::CSGetConstantBuffers1);
			cs = Ptr(cs, 300, s);
			ID3D11UnorderedAccessView *u[8] = {};
			c->CSGetUnorderedAccessViews(0, 8, u);
			for (unsigned i = 0; i < 8; i++) cs = View(cs, 400 + i, u[i]);
		} else {
			ID3D11Buffer *b[8] = {}; UINT stride[8] = {}, offset[8] = {};
			c->IAGetVertexBuffers(0, 8, b, stride, offset);
			for (unsigned i = 0; i < 8; i++) if (b[i]) { ia = Add(ia, stride[i]); ia = Add(ia, offset[i]); ia = Ptr(ia, i, b[i]); }
			ID3D11Buffer *ib = nullptr; DXGI_FORMAT f = DXGI_FORMAT_UNKNOWN; UINT off = 0;
			c->IAGetIndexBuffer(&ib, &f, &off);
			ia = Add(ia, f); ia = Add(ia, off); ia = Ptr(ia, 20, ib);
			ID3D11InputLayout *l = nullptr; c->IAGetInputLayout(&l); ia = Ptr(ia, 21, l);
			D3D11_PRIMITIVE_TOPOLOGY top; c->IAGetPrimitiveTopology(&top); ia = Add(ia, top);
			ID3D11VertexShader *v = nullptr; UINT n = 0; c->VSGetShader(&v, nullptr, &n);
			vs = Stage(c, &ID3D11DeviceContext1::VSGetShaderResources, &ID3D11DeviceContext1::VSGetConstantBuffers1); vs = Ptr(vs, 300, v);
			ID3D11PixelShader *p = nullptr; n = 0; c->PSGetShader(&p, nullptr, &n);
			ps = Stage(c, &ID3D11DeviceContext1::PSGetShaderResources, &ID3D11DeviceContext1::PSGetConstantBuffers1); ps = Ptr(ps, 300, p);
			ID3D11SamplerState *smp[16] = {}; c->PSGetSamplers(0, 16, smp);
			for (unsigned i = 0; i < 16; i++) ps = Ptr(ps, 500 + i, smp[i]);
			ID3D11RenderTargetView *rt[8] = {}; ID3D11DepthStencilView *ds = nullptr;
			c->OMGetRenderTargets(8, rt, &ds);
			for (unsigned i = 0; i < 8; i++) om = View(om, i, rt[i]);
			om = View(om, 10, ds);
			ID3D11BlendState *bs = nullptr; FLOAT bf[4]; UINT mask; c->OMGetBlendState(&bs, bf, &mask); om = Ptr(om, 11, bs); om = Add(om, bf); om = Add(om, mask);
			ID3D11DepthStencilState *dss = nullptr; UINT ref; c->OMGetDepthStencilState(&dss, &ref); om = Ptr(om, 12, dss); om = Add(om, ref);
			ID3D11RasterizerState *r = nullptr; c->RSGetState(&r); rs = Ptr(rs, 1, r);
			UINT nv = 16; D3D11_VIEWPORT vp[16] = {}; c->RSGetViewports(&nv, vp); rs = Crc(rs, vp, nv * sizeof(vp[0]));
			nv = 16; D3D11_RECT sc[16] = {}; c->RSGetScissorRects(&nv, sc); rs = Crc(rs, sc, nv * sizeof(sc[0]));
		}
		fprintf(out, "%d.%d %s", frame, call++, what);
		for (int a : args) fprintf(out, " %d", a);
		if (compute) fprintf(out, " | cs=%08x\n", cs);
		else fprintf(out, " | ia=%08x vs=%08x ps=%08x om=%08x rs=%08x\n", ia, vs, ps, om, rs);
	}
	void Line(const char *what, std::initializer_list<int> args)
	{
		counts[what]++;
		fprintf(out, "%d.%d %s", frame, call++, what);
		for (int a : args) fprintf(out, " %d", a);
		fprintf(out, "\n");
	}
	uint32_t ReadBuffer(ID3D11DeviceContext1 *c, ID3D11Resource *res);
	void Outputs(ID3D11DeviceContext1 *c)
	{
		ID3D11UnorderedAccessView *u[8] = {};
		c->CSGetUnorderedAccessViews(0, 8, u);
		for (int i = 0; i < 8; i++) {
			if (!u[i]) continue;
			ComPtr<ID3D11Resource> res; u[i]->GetResource(&res); u[i]->Release();
			fprintf(out, "%d.%d   u%d -> %08x\n", frame, call, i, ReadBuffer(c, res.Get()));
		}
	}
};
static Digest digest;

typedef ID3D11DeviceContext1 Ctx;

// What the DLL holds in place of the real context. The runtime rewrites the table of a context as it goes, so patching that does not last:
// every slot here jumps to the same slot of the real one, except for those the bench watches.
struct Proxy { void **table; Ctx *real; };
static Ctx *R(Ctx *c) { return ((Proxy*)c)->real; }

static bool no_draws;       // Timing: draws, dispatches and copies end at the runtime, so only the CPU side is measured
static bool in_harness;     // Calls the bench makes for itself
static unsigned long long native_calls;

static void STDMETHODCALLTYPE MyDrawIndexed(Ctx *c, UINT a, UINT b, INT d) { native_calls++; if (no_draws) return; if (digest.active) digest.State(R(c), "DrawIndexed", { (int)a, (int)b, d }, false); R(c)->DrawIndexed(a, b, d); }
static void STDMETHODCALLTYPE MyDraw(Ctx *c, UINT a, UINT b) { native_calls++; if (no_draws) return; if (digest.active) digest.State(R(c), "Draw", { (int)a, (int)b }, false); R(c)->Draw(a, b); }
static void STDMETHODCALLTYPE MyDrawIndexedInstanced(Ctx *c, UINT a, UINT b, UINT d, INT e, UINT f) { native_calls++; if (no_draws) return; if (digest.active) digest.State(R(c), "DrawIndexedInstanced", { (int)a, (int)b, (int)d, e, (int)f }, false); R(c)->DrawIndexedInstanced(a, b, d, e, f); }
static void STDMETHODCALLTYPE MyDrawInstanced(Ctx *c, UINT a, UINT b, UINT d, UINT e) { native_calls++; if (no_draws) return; if (digest.active) digest.State(R(c), "DrawInstanced", { (int)a, (int)b, (int)d, (int)e }, false); R(c)->DrawInstanced(a, b, d, e); }
static void STDMETHODCALLTYPE MyDrawIndexedInstancedIndirect(Ctx *c, ID3D11Buffer *b, UINT o) { native_calls++; if (no_draws) return; if (digest.active) digest.State(R(c), "DrawIndexedInstancedIndirect", { digest.Id(b), (int)o }, false); R(c)->DrawIndexedInstancedIndirect(b, o); }
static void STDMETHODCALLTYPE MyDrawInstancedIndirect(Ctx *c, ID3D11Buffer *b, UINT o) { native_calls++; if (no_draws) return; if (digest.active) digest.State(R(c), "DrawInstancedIndirect", { digest.Id(b), (int)o }, false); R(c)->DrawInstancedIndirect(b, o); }
static void STDMETHODCALLTYPE MyDispatch(Ctx *c, UINT x, UINT y, UINT z)
{
	native_calls++;
	if (no_draws) return;
	if (digest.active) digest.State(R(c), "Dispatch", { (int)x, (int)y, (int)z }, true);
	R(c)->Dispatch(x, y, z);
	if (digest.active) digest.Outputs(R(c));
}
static void STDMETHODCALLTYPE MyDispatchIndirect(Ctx *c, ID3D11Buffer *b, UINT o) { native_calls++; if (no_draws) return; if (digest.active) digest.State(R(c), "DispatchIndirect", { digest.Id(b), (int)o }, true); R(c)->DispatchIndirect(b, o); }
static void STDMETHODCALLTYPE MyCopySubresourceRegion(Ctx *c, ID3D11Resource *d, UINT ds, UINT x, UINT y, UINT z, ID3D11Resource *s, UINT ss, const D3D11_BOX *box)
{
	native_calls++;
	if (no_draws) return;
	if (digest.active && !in_harness) digest.Line("CopySubresourceRegion", { digest.Id(d), (int)ds, (int)x, (int)y, (int)z, digest.Id(s), (int)ss, box ? (int)box->left : -1, box ? (int)box->right : -1 });
	R(c)->CopySubresourceRegion(d, ds, x, y, z, s, ss, box);
}
static void STDMETHODCALLTYPE MyCopyResource(Ctx *c, ID3D11Resource *d, ID3D11Resource *s)
{
	native_calls++;
	if (no_draws) return;
	if (digest.active && !in_harness) digest.Line("CopyResource", { digest.Id(d), digest.Id(s) });
	R(c)->CopyResource(d, s);
	if (digest.active && !in_harness) { auto i = digest.contents.find(s); if (i != digest.contents.end()) digest.contents[d] = i->second; }
}
static void STDMETHODCALLTYPE MyClearUavUint(Ctx *c, ID3D11UnorderedAccessView *u, const UINT *v)
{
	if (no_draws) return;
	if (digest.active) { u->AddRef(); digest.Line("ClearUavUint", { (int)digest.View(0, 0, u), (int)v[0], (int)v[1], (int)v[2], (int)v[3] }); }
	R(c)->ClearUnorderedAccessViewUint(u, v);
}
static void STDMETHODCALLTYPE MyClearUavFloat(Ctx *c, ID3D11UnorderedAccessView *u, const FLOAT *v)
{
	if (no_draws) return;
	if (digest.active) { u->AddRef(); digest.Line("ClearUavFloat", { (int)digest.View(0, 0, u), *(int*)&v[0], *(int*)&v[1], *(int*)&v[2], *(int*)&v[3] }); }
	R(c)->ClearUnorderedAccessViewFloat(u, v);
}
static HRESULT STDMETHODCALLTYPE MyMap(Ctx *c, ID3D11Resource *r, UINT sub, D3D11_MAP type, UINT flags, D3D11_MAPPED_SUBRESOURCE *m)
{
	HRESULT hr = R(c)->Map(r, sub, type, flags, m);
	if (SUCCEEDED(hr) && digest.active && !in_harness && type == D3D11_MAP_WRITE_DISCARD) {
		D3D11_RESOURCE_DIMENSION dim; r->GetType(&dim);
		UINT size = m->RowPitch;
		if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) { D3D11_BUFFER_DESC d; ((ID3D11Buffer*)r)->GetDesc(&d); size = d.ByteWidth; }
		if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE1D) { D3D11_TEXTURE1D_DESC d; ((ID3D11Texture1D*)r)->GetDesc(&d); size = d.Width * 16; }
		memset(m->pData, 0, size);
		digest.mapped[r] = { m->pData, size };
	}
	return hr;
}
static void STDMETHODCALLTYPE MyUnmap(Ctx *c, ID3D11Resource *r, UINT sub)
{
	auto i = digest.mapped.find(r);
	if (i != digest.mapped.end()) {
		digest.contents[r] = Digest::Crc(0, i->second.data, i->second.size);
		digest.Id(r);
		digest.mapped.erase(i);
	}
	R(c)->Unmap(r, sub);
}
uint32_t Digest::ReadBuffer(ID3D11DeviceContext1 *c, ID3D11Resource *res)
{
	D3D11_RESOURCE_DIMENSION dim; res->GetType(&dim);
	in_harness = true;
	uint32_t h = 0;
	D3D11_MAPPED_SUBRESOURCE m;
	if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
		D3D11_BUFFER_DESC d; ((ID3D11Buffer*)res)->GetDesc(&d);
		d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0; d.StructureByteStride = 0;
		ComPtr<ID3D11Buffer> s; check(device->CreateBuffer(&d, nullptr, &s), "staging buffer");
		c->CopyResource(s.Get(), res);
		check(c->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m), "map staging buffer");
		h = Crc(0, m.pData, d.ByteWidth);
		c->Unmap(s.Get(), 0);
	} else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
		D3D11_TEXTURE2D_DESC d; ((ID3D11Texture2D*)res)->GetDesc(&d);
		UINT row = d.Width * 4;
		d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
		ComPtr<ID3D11Texture2D> s; check(device->CreateTexture2D(&d, nullptr, &s), "staging texture");
		c->CopyResource(s.Get(), res);
		check(c->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m), "map staging texture");
		for (UINT y = 0; y < d.Height; y++) h = Crc(h, (BYTE*)m.pData + y * m.RowPitch, row);
		c->Unmap(s.Get(), 0);
	}
	in_harness = false;
	return h;
}

static Ctx *MakeProxy(Ctx *real)
{
	const int SLOTS = 160, SIZE = 16;
	auto code = (BYTE*)VirtualAlloc(nullptr, SLOTS * SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
	auto table = new void*[SLOTS];
	for (int i = 0; i < SLOTS; i++) {
		BYTE *t = code + i * SIZE;
		// mov rcx, [rcx+8]; mov rax, [rcx]; jmp [rax + i*8]
		const BYTE op[] = { 0x48, 0x8b, 0x49, 0x08, 0x48, 0x8b, 0x01, 0xff, 0xa0 };
		memcpy(t, op, sizeof(op));
		*(int*)(t + sizeof(op)) = i * 8;
		table[i] = t;
	}
#define WATCH(slot, name) table[slot] = (void*)My##name
	WATCH(12, DrawIndexed); WATCH(13, Draw); WATCH(14, Map); WATCH(15, Unmap); WATCH(20, DrawIndexedInstanced); WATCH(21, DrawInstanced);
	WATCH(39, DrawIndexedInstancedIndirect); WATCH(40, DrawInstancedIndirect); WATCH(41, Dispatch); WATCH(42, DispatchIndirect);
	WATCH(46, CopySubresourceRegion); WATCH(47, CopyResource); WATCH(51, ClearUavUint); WATCH(52, ClearUavFloat);
	return (Ctx*)new Proxy{ table, real };
}
static int ReplacePointers(void *object, void *from, void *to, int words)
{
	int n = 0;
	for (int i = 1; i < words; i++) if (((void**)object)[i] == from) { ((void**)object)[i] = to; n++; }
	return n;
}
static bool no_present;
static HRESULT (STDMETHODCALLTYPE *RealPresent)(IDXGISwapChain*, UINT, UINT);
static HRESULT STDMETHODCALLTYPE MyPresent(IDXGISwapChain *s, UINT a, UINT b) { return no_present ? S_OK : RealPresent(s, a, b); }

// ---------------------------------------------------------------- the game

struct Game {
	Scene scene;
	HMODULE dll = nullptr;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> base_context;
	ComPtr<ID3D11DeviceContext1> context;   // What the game sees
	ComPtr<ID3D11DeviceContext1> native;
	Ctx *proxy = nullptr;
	ComPtr<IDXGISwapChain> swap;
	ComPtr<ID3D11RenderTargetView> rtv;
	ComPtr<ID3D11Texture2D> back, depth;
	ComPtr<ID3D11DepthStencilView> dsv;
	std::vector<ComPtr<ID3D11VertexShader>> vs;
	std::vector<ComPtr<ID3D11PixelShader>> ps;
	std::vector<ComPtr<ID3D11ComputeShader>> cs;
	ComPtr<ID3D11InputLayout> layout;
	std::vector<ComPtr<ID3D11Buffer>> char_vb, bg_vb;
	ComPtr<ID3D11Buffer> ib, bones[2], shape_out, args;
	std::vector<ComPtr<ID3D11Buffer>> cbs;
	std::vector<ComPtr<ID3D11ShaderResourceView>> textures, bg_textures;
	ComPtr<ID3D11ShaderResourceView> bones_srv;
	ComPtr<ID3D11UnorderedAccessView> shape_uav;

	ComPtr<ID3DBlob> Compile(const std::string &source, const char *entry, const char *target)
	{
		ComPtr<ID3DBlob> code, errors;
		HRESULT hr = D3DCompile(source.data(), source.size(), "bench", nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &errors);
		if (FAILED(hr)) throw std::runtime_error(std::string("shader: ") + (errors ? (char*)errors->GetBufferPointer() : "?"));
		return code;
	}
	ComPtr<ID3D11Buffer> Buffer(const std::vector<uint8_t> &data, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT)
	{
		auto desc = BufferDesc((UINT)data.size(), bind, usage);
		D3D11_SUBRESOURCE_DATA init = { data.data() };
		ComPtr<ID3D11Buffer> b;
		check(device->CreateBuffer(&desc, &init, &b), "buffer");
		return b;
	}
	ComPtr<ID3D11ShaderResourceView> Texture(int seed)
	{
		auto desc = TextureDesc();
		auto data = SeededBytes(seed, TEXTURE_BYTES);
		D3D11_SUBRESOURCE_DATA init = { data.data(), TEXTURE_SIZE * 4, 0 };
		ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11ShaderResourceView> v;
		check(device->CreateTexture2D(&desc, &init, &t), "texture");
		check(device->CreateShaderResourceView(t.Get(), nullptr, &v), "texture view");
		return v;
	}

	void Create(bool native_only)
	{
		wchar_t system[MAX_PATH]; GetSystemDirectoryW(system, MAX_PATH);
		HMODULE dxgi = LoadLibraryW((std::wstring(system) + L"\\dxgi.dll").c_str());
		HMODULE d3d = LoadLibraryW((std::wstring(system) + L"\\d3d11.dll").c_str());
		auto factory_fn = (decltype(&CreateDXGIFactory1))GetProcAddress(dxgi, "CreateDXGIFactory1");
		ComPtr<IDXGIFactory4> factory;
		check(factory_fn(IID_PPV_ARGS(&factory)), "factory");
		ComPtr<IDXGIAdapter> warp;
		check(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)), "software adapter");
		RealAdapterGetDesc = PatchVtable(warp.Get(), 8, FakeAdapterGetDesc);

		decltype(&D3D11CreateDeviceAndSwapChain) create;
		if (native_only) {
			create = (decltype(create))GetProcAddress(d3d, "D3D11CreateDeviceAndSwapChain");
		} else {
			wchar_t path[MAX_PATH]; GetModuleFileNameW(nullptr, path, MAX_PATH);
			wcscpy_s(wcsrchr(path, L'\\') + 1, 20, L"d3d11.dll");
			dll = LoadLibraryW(path);
			require(dll != nullptr, "the DLL does not load");
			real_keys = opt("realkeys", 0) != 0;
			RealGetAsyncKeyState = (decltype(&GetAsyncKeyState))PatchImport(dll, "user32.dll", "GetAsyncKeyState", real_keys ? (void*)CountedGetAsyncKeyState : (void*)FakeGetAsyncKeyState);
			PatchImport(dll, "kernel32.dll", "QueryPerformanceCounter", (void*)FakeQueryPerformanceCounter);
			if (options["mode"] == "check") {
				PatchImport(dll, "kernel32.dll", "GetTickCount64", (void*)FakeTickCount64);
				PatchImport(dll, "kernel32.dll", "GetTickCount", (void*)FakeTickCount);
			}
			create = (decltype(create))GetProcAddress(dll, "D3D11CreateDeviceAndSwapChain");
		}
		HWND window = CreateWindowExW(0, L"STATIC", L"bench", WS_POPUP, 0, 0, RT_SIZE, RT_SIZE, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
		require(window != nullptr, "window");
		DXGI_SWAP_CHAIN_DESC sd = {};
		sd.BufferDesc.Width = sd.BufferDesc.Height = RT_SIZE;
		sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		sd.SampleDesc.Count = 1;
		sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		sd.BufferCount = 1;
		sd.OutputWindow = window;
		sd.Windowed = TRUE;
		D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
		check(create(warp.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &sd, &swap, &device, nullptr, &base_context), "device");
		check(base_context.As(&context), "context1");
		if (native_only) {
			native = context;
		} else {
			ComPtr<IUnknown> raw;
			check(context->QueryInterface(IID_Unwrapped, (void**)raw.GetAddressOf()), "unwrapped context: the DLL did not wrap the device");
			check(raw.As(&native), "native context1");
		}
		proxy = MakeProxy(native.Get());
		if (native_only) {
			context.Detach();
			*context.GetAddressOf() = proxy;
		} else {
			require(ReplacePointers(context.Get(), native.Get(), proxy, 64) >= 1, "the context the DLL holds was not found");
			ReplacePointers(device.Get(), native.Get(), proxy, 32);
		}
		ComPtr<IUnknown> raw_swap;
		if (native_only) check(swap.As(&raw_swap), "swap chain"); else check(swap->QueryInterface(IID_Unwrapped, (void**)raw_swap.GetAddressOf()), "unwrapped swap chain");
		ComPtr<IDXGISwapChain> ns; check(raw_swap.As(&ns), "native swap chain");
		if (auto real = PatchVtable(ns.Get(), 8, MyPresent)) RealPresent = real;

		check(swap->GetBuffer(0, IID_PPV_ARGS(&back)), "back buffer");
		check(device->CreateRenderTargetView(back.Get(), nullptr, &rtv), "back buffer view");
		CD3D11_TEXTURE2D_DESC dd(DXGI_FORMAT_D24_UNORM_S8_UINT, RT_SIZE, RT_SIZE, 1, 1, D3D11_BIND_DEPTH_STENCIL);
		check(device->CreateTexture2D(&dd, nullptr, &depth), "depth");
		check(device->CreateDepthStencilView(depth.Get(), nullptr, &dsv), "depth view");

		for (int i = 0; i < scene.vs; i++) {
			auto code = Compile(VertexShaderSource(i), "main", "vs_5_0");
			ComPtr<ID3D11VertexShader> s;
			check(device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &s), "vertex shader");
			vs.push_back(s);
			if (!i) {
				D3D11_INPUT_ELEMENT_DESC e[] = {
					{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
					{ "TEXCOORD", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
				};
				check(device->CreateInputLayout(e, 2, code->GetBufferPointer(), code->GetBufferSize(), &layout), "layout");
			}
		}
		for (int i = 0; i < scene.ps; i++) {
			auto code = Compile(PixelShaderSource(i), "main", "ps_5_0");
			ComPtr<ID3D11PixelShader> s;
			check(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &s), "pixel shader");
			ps.push_back(s);
		}
		for (int i = 0; i < 4; i++) {
			auto code = Compile(ComputeShaderSource(i), "main", "cs_5_0");
			ComPtr<ID3D11ComputeShader> s;
			check(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &s), "compute shader");
			cs.push_back(s);
		}
		for (int i = 0; i < scene.chars; i++) char_vb.push_back(Buffer(SeededBytes(CharVbSeed(i), CHAR_VB_BYTES), D3D11_BIND_VERTEX_BUFFER));
		for (int i = 0; i < scene.bgvb; i++) bg_vb.push_back(Buffer(SeededBytes(BgVbSeed(i), CHAR_VB_BYTES), D3D11_BIND_VERTEX_BUFFER));
		ib = Buffer(IndexBytes(scene), D3D11_BIND_INDEX_BUFFER);
		{
			std::vector<uint8_t> data(256 * 48);
			for (size_t i = 0; i < data.size() / 4; i++) ((float*)data.data())[i] = (i % 12) % 5 == 0 ? 1.0f : 0.0f;
			for (auto &b : bones) b = Buffer(data, D3D11_BIND_CONSTANT_BUFFER);
		}
		for (int i = 0; i < 16; i++) {
			CD3D11_BUFFER_DESC d(256, D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, D3D11_CPU_ACCESS_WRITE);
			ComPtr<ID3D11Buffer> b; check(device->CreateBuffer(&d, nullptr, &b), "constant buffer"); cbs.push_back(b);
		}
		{
			auto desc = ShapeOutDesc();
			check(device->CreateBuffer(&desc, nullptr, &shape_out), "shape output");
			CD3D11_UNORDERED_ACCESS_VIEW_DESC v(shape_out.Get(), DXGI_FORMAT_R32_UINT, 0, desc.ByteWidth / 4);
			check(device->CreateUnorderedAccessView(shape_out.Get(), &v, &shape_uav), "shape output view");
		}
		for (int c = 0; c < scene.chars; c++) for (int t = 0; t < scene.texs; t++) textures.push_back(Texture(TextureSeed(c, t)));
		for (int t = 0; t < 32; t++) bg_textures.push_back(Texture(BgTextureSeed(t)));
	}

	void BeginFrame()
	{
		ID3D11RenderTargetView *r[] = { rtv.Get() };
		context->OMSetRenderTargets(1, r, dsv.Get());
		const float black[4] = {};
		context->ClearRenderTargetView(rtv.Get(), black);
		context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
		CD3D11_VIEWPORT vp(0.0f, 0.0f, (float)RT_SIZE, (float)RT_SIZE);
		context->RSSetViewports(1, &vp);
		context->IASetInputLayout(layout.Get());
		context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	}
	void BindMesh(ID3D11Buffer *vb)
	{
		ID3D11Buffer *b[] = { vb, vb };
		UINT stride[] = { 12, 4 }, offset[] = { 0, 0 };
		context->IASetVertexBuffers(0, 2, b, stride, offset);
		context->IASetIndexBuffer(ib.Get(), DXGI_FORMAT_R16_UINT, 0);
	}
	// Draws no script section matches, as most of a scene:
	void Background(int draws, int seed)
	{
		for (int i = 0; i < draws; i++) {
			int k = i * 7 + seed;
			BindMesh(bg_vb[k % bg_vb.size()].Get());
			context->VSSetShader(vs[k % vs.size()].Get(), nullptr, 0);
			context->PSSetShader(ps[k % ps.size()].Get(), nullptr, 0);
			ID3D11ShaderResourceView *t[4] = { bg_textures[k % 32].Get(), bg_textures[(k + 1) % 32].Get(), bg_textures[(k + 2) % 32].Get(), bg_textures[(k + 3) % 32].Get() };
			context->PSSetShaderResources(0, 4, t);
			context->DrawIndexed(30 + k % 60, 0, 0);
		}
	}
	// The visible characters, every component once per pass:
	void Characters(int passes, int frame)
	{
		for (int p = 0; p < passes; p++) {
			for (int v = 0; v < scene.vis; v++) {
				int c = v % scene.chars;
				BindMesh(char_vb[c].Get());
				ID3D11Buffer *b[] = { bones[0].Get(), bones[1].Get() };
				context->VSSetConstantBuffers(3, 2, b);
				context->VSSetShader(vs[(p * 3 + 1) % vs.size()].Get(), nullptr, 0);
				context->PSSetShader(ps[p % ps.size()].Get(), nullptr, 0);
				for (int k = 0; k < scene.comps; k++) {
					ID3D11ShaderResourceView *t[8];
					for (int i = 0; i < 8; i++) t[i] = i < scene.texs ? textures[c * scene.texs + (i + k) % scene.texs].Get() : bg_textures[i].Get();
					context->PSSetShaderResources(0, 8, t);
					context->DrawIndexed(ComponentCount(k), ComponentFirst(k), 0);
				}
			}
		}
	}
	void Compute(int dispatches)
	{
		for (int i = 0; i < dispatches; i++) {
			context->CSSetShader(cs[i % cs.size()].Get(), nullptr, 0);
			ID3D11UnorderedAccessView *u[] = { shape_uav.Get() };
			UINT keep = (UINT)-1;
			context->CSSetUnorderedAccessViews(0, 1, u, &keep);
			context->Dispatch(1, 1, 1);
		}
		ID3D11UnorderedAccessView *none[] = { nullptr };
		UINT keep = (UINT)-1;
		context->CSSetUnorderedAccessViews(0, 1, none, &keep);
	}
	// Constant buffer updates, which reach the runtime but no script:
	void Maps(int count)
	{
		for (int i = 0; i < count; i++) {
			D3D11_MAPPED_SUBRESOURCE m;
			ID3D11Buffer *b = cbs[i % cbs.size()].Get();
			if (SUCCEEDED(context->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
				memset(m.pData, i, 256);
				context->Unmap(b, 0);
			}
			context->VSSetConstantBuffers(0, 1, &b);
		}
	}
	void Present() { check(swap->Present(0, 0), "present"); }
	void NextTick(double ms = 17) { fake_clock.QuadPart += (LONGLONG)(ms * clock_rate.QuadPart / 1000); }
};

static void PrintStat(const char *name, const std::vector<double> &v, double per, const char *unit)
{
	printf("%-26s median %9.4f %s  p10 %9.4f  p90 %9.4f\n", name, Median(v) * per, unit, Quantile(v, .1) * per, Quantile(v, .9) * per);
}

static HANDLE OpenControlPipe()
{
	HANDLE pipe = INVALID_HANDLE_VALUE;
	const std::wstring name = L"\\\\.\\pipe\\XXMI.Control." + std::to_wstring(GetCurrentProcessId());
	for (int i = 0; i < 100 && pipe == INVALID_HANDLE_VALUE; i++) {
		pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
		if (pipe == INVALID_HANDLE_VALUE) Sleep(20);
	}
	DWORD message = PIPE_READMODE_MESSAGE;
	SetNamedPipeHandleState(pipe, &message, nullptr, nullptr);
	return pipe;
}

static void RunFrames(Game &g)
{
	const int frames = opt("frames", 300), warm = opt("warm", 60);
	const int bg = opt("bg", 2000), passes = opt("passes", 3), disp = opt("disp", 200), maps = opt("maps", 2000);
	no_draws = no_present = true;
	std::vector<double> tb, tc, td, tm, tp;
	unsigned long long calls_before = 0, calls_chars = 0;
	bool sample = opt("sample", 0) != 0;
	std::string section = opts("section", "all");
	auto want = [&](const char *s) { return section == "all" || section == s; };
	// With perf=1 a tool asks for `perf` all the time, so the runtime measures itself:
	std::atomic<bool> quit{ false };
	std::string measured;
	std::thread tool;
	if (opt("perf", 0)) tool = std::thread([&] {
		HANDLE pipe = OpenControlPipe();
		std::string buffer(1 << 20, 0);
		for (; !quit; Sleep(100)) {
			DWORD n = 0;
			WriteFile(pipe, "xxmi/1 a perf", 13, &n, nullptr);
			if (ReadFile(pipe, buffer.data(), (DWORD)buffer.size(), &n, nullptr)) measured.assign(buffer.data(), n);
		}
		CloseHandle(pipe);
	});
	if (sample) sampler.Start();
	int keys = 0;
	for (int f = 0; f < warm + frames; f++) {
		bool timed = f >= warm;
		g.BeginFrame();
		if (sample && timed) sampler.on = section != "present";
		LONGLONG t0 = Now();
		if (want("bg")) g.Background(bg, f);
		LONGLONG t1 = Now();
		calls_before = native_calls;
		if (want("chars")) g.Characters(passes, f);
		calls_chars = native_calls - calls_before;
		LONGLONG t2 = Now();
		if (want("compute")) g.Compute(disp);
		LONGLONG t3 = Now();
		if (want("maps")) g.Maps(maps);
		LONGLONG t4 = Now();
		sampler.on = sample && timed && (section == "all" || section == "present");
		int k0 = key_calls;
		LONGLONG t5 = Now();
		g.Present();
		LONGLONG t6 = Now();
		keys = key_calls - k0;
		sampler.on = false;
		g.native->Flush();
		if (!timed) continue;
		tb.push_back(Ms(t1 - t0)); tc.push_back(Ms(t2 - t1)); td.push_back(Ms(t3 - t2)); tm.push_back(Ms(t4 - t3)); tp.push_back(Ms(t6 - t5));
	}
	quit = true;
	while (tool.joinable()) {
		if (WaitForSingleObject(tool.native_handle(), 0) == WAIT_OBJECT_0) tool.join();
		else g.Present(); // it may wait for an answer
	}
	if (size_t at = measured.find("\"mods\":{\"ms\""); at != measured.npos) printf("measured by the runtime: %s\n", measured.substr(at, measured.find("\"packs\"") - at).c_str());
	int char_draws = passes * g.scene.vis * g.scene.comps;
	PrintStat("background, per draw", tb, 1e3 / std::max(bg, 1), "us");
	PrintStat("characters, per draw", tc, 1e3 / std::max(char_draws, 1), "us");
	PrintStat("compute, per dispatch", td, 1e3 / std::max(disp, 1), "us");
	PrintStat("map+unmap+bind", tm, 1e3 / std::max(maps, 1), "us");
	PrintStat("present", tp, 1e3, "us");
	printf("character draws %d, native draws/dispatches/copies for them %llu, key polls per frame %d\n", char_draws, calls_chars, keys);
	if (sample) { sampler.Stop(); sampler.Report(g.dll, opt("top", 40)); }
}

static void PrintMemory(const char *what)
{
	Memory m = ReadMemory();
	printf("%-26s private %8.1f MB  working set %8.1f MB  heap %8.1f MB  peak private %8.1f MB\n", what, m.private_mb, m.working_mb, m.heap_mb, m.peak_private_mb);
}

// Which block sizes the heap is made of, to tell what a type costs by its size:
static void Census(int top)
{
	std::map<size_t, size_t> counts;
	size_t blocks = 0, bytes = 0, overhead = 0;
	std::vector<std::pair<size_t, size_t>> found;
	found.reserve(1 << 22);
	HANDLE heap = GetProcessHeap();
	HeapLock(heap);
	PROCESS_HEAP_ENTRY e = {};
	while (HeapWalk(heap, &e)) if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY && found.size() < found.capacity()) found.push_back({ e.cbData, e.cbOverhead });
	HeapUnlock(heap);
	for (auto &f : found) { counts[f.first]++; blocks++; bytes += f.first; overhead += f.second; }
	printf("heap: %zu blocks, %.1f MB, overhead %.1f MB\n", blocks, bytes / 1048576.0, overhead / 1048576.0);
	std::vector<std::pair<size_t, size_t>> rows;
	for (auto &c : counts) rows.push_back({ c.first * c.second, c.first });
	std::sort(rows.rbegin(), rows.rend());
	for (int i = 0; i < top && i < (int)rows.size(); i++) printf("  size %8zu x %7zu = %7.2f MB\n", rows[i].second, counts[rows[i].second], rows[i].first / 1048576.0);
}

static void RunLoad(Game &g, LONGLONG create_ticks)
{
	const int reloads = opt("reloads", 5);
	bool sample = opt("sample", 0) != 0;
	no_draws = no_present = true;
	printf("device creation %.1f ms\n", Ms(create_ticks));
	PrintMemory("before the first load");
	if (sample) { sampler.Start(); sampler.on = opts("section", "all") != "reload"; }
	LONGLONG t0 = Now();
	g.Present(); // The first Present loads the scripts
	LONGLONG t1 = Now();
	sampler.on = false;
	printf("first load %.1f ms\n", Ms(t1 - t0));
	PrintMemory("after the first load");
	if (opt("regions", 0)) {
		HEAP_SUMMARY h = { sizeof(h) };
		HeapSummary(GetProcessHeap(), 0, &h);
		printf("process heap: allocated %.1f MB, committed %.1f MB, reserved %.1f MB\n", h.cbAllocated / 1048576.0, h.cbCommitted / 1048576.0, h.cbReserved / 1048576.0);
		HANDLE heaps[64]; DWORD n = GetProcessHeaps(64, heaps);
		for (DWORD i = 1; i < n; i++) { HEAP_SUMMARY o = { sizeof(o) }; HeapSummary(heaps[i], 0, &o); printf("another heap: allocated %.1f MB, committed %.1f MB\n", o.cbAllocated / 1048576.0, o.cbCommitted / 1048576.0); }
		std::map<void*, std::pair<size_t, DWORD>> by;
		size_t image = 0, priv = 0;
		MEMORY_BASIC_INFORMATION m;
		for (char *at = nullptr; VirtualQuery(at, &m, sizeof(m)); at = (char*)m.BaseAddress + m.RegionSize) {
			if (m.State != MEM_COMMIT) continue;
			if (m.Type == MEM_PRIVATE) { by[m.AllocationBase].first += m.RegionSize; by[m.AllocationBase].second = m.AllocationProtect; priv += m.RegionSize; }
			if (m.Type == MEM_IMAGE && (m.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) image += m.RegionSize;
		}
		printf("private %.1f MB, written image pages %.1f MB\n", priv / 1048576.0, image / 1048576.0);
		std::vector<std::pair<size_t, void*>> list;
		for (auto &b : by) list.push_back({ b.second.first, b.first });
		std::sort(list.rbegin(), list.rend());
		for (int i = 0; i < 16 && i < (int)list.size(); i++) printf("  region %p %.2f MB protect %x\n", list[i].second, list[i].first / 1048576.0, by[list[i].second].second);
	}
	if (opt("optimize", 0)) {
		HEAP_OPTIMIZE_RESOURCES_INFORMATION info = { HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION, 0 };
		LONGLONG a = Now();
		HeapSetInformation(nullptr, HeapOptimizeResources, &info, sizeof(info));
		printf("heap optimised in %.2f ms\n", Ms(Now() - a));
		PrintMemory("after that");
		a = Now(); HeapCompact(GetProcessHeap(), 0);
		printf("heap compacted in %.2f ms\n", Ms(Now() - a));
		PrintMemory("after that");
	}
	std::vector<double> times;
	double first_private = 0, last_private = 0;
	const bool leaks = opt("leaks", 0) != 0;
	if (leaks) { LeakTracer::brief = opt("brief", 0) != 0; LeakTracer::Hook(); }
	for (int i = 0; i < reloads; i++) {
		for (int k = 0; k < 3; k++) g.Present();
		f10_down = true;
		LeakTracer::on = leaks && i == reloads / 2;
		sampler.on = sample && opts("section", "all") != "first";
		LONGLONG a = Now();
		g.Present();
		LONGLONG b = Now();
		sampler.on = false;
		f10_down = false;
		g.Present();
		g.native->Flush(); // D3D keeps what was released until then, and nothing here presents
		times.push_back(Ms(b - a));
		Memory m = ReadMemory();
		if (i == 0) first_private = m.heap_mb;
		last_private = m.heap_mb;
		if (opt("verbose", 0)) printf("reload %d: %.1f ms, heap %.2f MB, private %.1f MB\n", i + 1, times.back(), m.heap_mb, m.private_mb);
	}
	if (reloads) {
		printf("reload median %.1f ms  min %.1f  max %.1f  (%d reloads)\n", Median(times), Quantile(times, 0), Quantile(times, 1), reloads);
		printf("heap growth from reload 1 to %d: %.3f MB\n", reloads, last_private - first_private);
		PrintMemory("after the reloads");
	}
	if (leaks) LeakTracer::Report(g.dll, opt("top", 40));
	if (opt("census", 0)) Census(opt("census", 0));
	std::vector<double> tp;
	for (int i = 0; i < 200; i++) { LONGLONG a = Now(); g.Present(); tp.push_back(Ms(Now() - a)); }
	PrintStat("present after load", tp, 1e3, "us");
	if (sample) { sampler.Stop(); sampler.Report(g.dll, opt("top", 40)); }
}

// What a tool that asks over the control pipe costs the frames its answers are made in.
static void RunControl(Game &g)
{
	const int rounds = opt("rounds", 60);
	no_draws = no_present = true;
	for (int i = 0; i < 10; i++) g.Present();

	HANDLE pipe = OpenControlPipe();
	if (pipe == INVALID_HANDLE_VALUE) { printf("no control pipe\n"); return; }

	std::atomic<int> state{ 0 }; // 1: a request is on its way, 2: answered
	std::atomic<bool> quit{ false };
	std::string request, answer;
	std::thread client([&] {
		std::string buffer(2 << 20, 0);
		while (!quit) {
			if (state != 1) { YieldProcessor(); continue; }
			DWORD n = 0;
			WriteFile(pipe, request.data(), (DWORD)request.size(), &n, nullptr);
			n = 0;
			ReadFile(pipe, buffer.data(), (DWORD)buffer.size(), &n, nullptr);
			answer.assign(buffer.data(), n);
			state = 2;
		}
	});
	auto ask = [&](const std::string &words, std::vector<double> *frames, int *took) {
		request = "xxmi/1 a " + words;
		state = 1;
		for (int i = 0; state != 2 && i < 2000000; i++) {
			LONGLONG a = Now();
			g.Present();
			double ms = Ms(Now() - a);
			if (frames) frames->push_back(ms);
			if (took) ++*took;
			if (ms < 0.05) { LONGLONG until = Now() + clock_rate.QuadPart / 2000; while (Now() < until && state != 2) YieldProcessor(); }
		}
		return answer;
	};
	auto field = [](const std::string &text, const char *name) {
		size_t at = text.find("\"" + std::string(name) + "\":");
		return at == text.npos ? std::string("?") : text.substr(at + strlen(name) + 3, text.find_first_of(",}", at) - at - strlen(name) - 3);
	};
	const std::string status = ask("status", nullptr, nullptr);
	printf("scripts %s, generation %s\n", field(status, "scripts").c_str(), field(status, "generation").c_str());
	const std::string generation = field(status, "generation");

	std::vector<double> idle;
	for (int i = 0; i < 400; i++) { LONGLONG a = Now(); g.Present(); idle.push_back(Ms(Now() - a)); }
	PrintStat("idle frame", idle, 1e3, "us");
	for (const std::string &words : { std::string("status"), std::string("matches"), std::string("list"), std::string("hotkeys"), "files " + generation + " 0", "matches " + generation + " " + opts("script", "1") + " 0", std::string("perf"), std::string("pack"), "values " + generation + " 0-63" }) {
		std::vector<double> worst; // of each request
		double first = 0; size_t bytes = 0; int took = 0;
		for (int i = 0; i < rounds; i++) {
			std::vector<double> frames;
			bytes = ask(words, &frames, &took).size();
			double w = frames.empty() ? 0 : *std::max_element(frames.begin(), frames.end());
			if (!i) first = w; else worst.push_back(w);
			for (int k = 0; k < 3; k++) g.Present();
		}
		printf("%-22s worst frame: first %8.1f us, then median %8.1f us, p90 %8.1f us, answer %zu bytes, %.1f frames each\n", words.c_str(), first * 1e3, Median(worst) * 1e3, Quantile(worst, 0.9) * 1e3, bytes, (double)took / rounds);
	}
	// A Mod switched off and on, to the frame that shows it. The first time finds out what belongs to which, unless `pack` has had the time for it:
	for (const bool prepared : { false, true }) {
		ask("reload", nullptr, nullptr);
		std::string at = field(ask("status", nullptr, nullptr), "generation");
		if (prepared) { ask("pack", nullptr, nullptr); for (int i = 0; i < 300; i++) g.Present(); }
		std::vector<double> off, on;
		double first = 0;
		for (int i = 0; i < rounds; i++) {
			for (const char *word : { "disable", "enable" }) {
				std::vector<double> frames;
				const std::string reply = ask("pack " + std::string(word) + " " + at + " 0 force", &frames, nullptr);
				if (reply.find("\"ok\":true") == reply.npos) { printf("pack: %s\n", reply.c_str()); i = rounds; break; }
				at = field(reply, "generation");
				const double w = *std::max_element(frames.begin(), frames.end());
				if (!i && *word == 'd') first = w; else (*word == 'd' ? off : on).push_back(w);
			}
		}
		printf("a Mod off and on, %s worst frame: first %8.1f us, then off %8.1f us, on %8.1f us\n", prepared ? "after pack:" : "unprepared:", first * 1e3, Median(off) * 1e3, Median(on) * 1e3);
	}
	quit = true;
	client.join();
	CloseHandle(pipe);
}

// What a long session leaves behind: the shaders, buffers and textures a game creates as it goes.
static void RunSession(Game &g)
{
	no_draws = no_present = true;
	g.Present();
	int shaders = opt("shaders", 1500), resources = opt("resources", 20000);
	std::vector<ComPtr<ID3DBlob>> codes;
	size_t bytes = 0;
	for (int i = 0; i < shaders; i++) {
		std::string source = PixelShaderSource(i);
		// Long enough to be like the shaders of a game:
		std::string more = "Texture2D T[12] : register(t4); SamplerState S : register(s0); cbuffer K : register(b1) { float4 k[40]; }; float4 work(float2 uv) { float4 o = 0;";
		for (int n = 0; n < 40; n++) more += "o += T[" + std::to_string((n * 5 + i) % 12) + "].SampleLevel(S, uv * k[" + std::to_string((n + i) % 40) + "].xy + o.zw * " + std::to_string(n + i % 9) + ".25, 0) * k[" + std::to_string((n * 3) % 40) + "]; o = normalize(o + k[" + std::to_string(n) + "]);";
		more += "return o; }";
		source = more + source;
		source.insert(source.rfind("return A.Load"), "if (i.color.w > 2) return work(i.pos.xy);");
		codes.push_back(g.Compile(source, "main", "ps_5_0"));
		bytes += codes.back()->GetBufferSize();
	}
	double before = ReadMemory().heap_mb;
	LONGLONG t0 = Now();
	std::vector<ComPtr<ID3D11PixelShader>> made;
	for (auto &c : codes) {
		ComPtr<ID3D11PixelShader> s;
		check(g.device->CreatePixelShader(c->GetBufferPointer(), c->GetBufferSize(), nullptr, &s), "session shader");
		made.push_back(s);
	}
	LONGLONG t1 = Now();
	double with_shaders = ReadMemory().heap_mb;
	printf("%d shaders of %.1f KB on average\n", shaders, bytes / 1024.0 / shaders);
	printf("heap for the shaders, MB   median %9.2f\ncreating a shader, us      median %9.2f\n", with_shaders - before, Ms(t1 - t0) * 1000 / shaders);
	g.BeginFrame();
	g.BindMesh(g.bg_vb[0].Get());
	g.context->VSSetShader(g.vs[0].Get(), nullptr, 0);
	LONGLONG t2 = Now();
	for (auto &s : made) { g.context->PSSetShader(s.Get(), nullptr, 0); g.context->DrawIndexed(3, 0, 0); }
	LONGLONG t3 = Now();
	printf("first draw with it, us     median %9.2f\n", Ms(t3 - t2) * 1000 / shaders);
	double before_resources = ReadMemory().heap_mb;
	LONGLONG t4 = Now();
	for (int i = 0; i < resources; i++) {
		uint32_t data[64] = { (uint32_t)i, 7 };
		auto d = BufferDesc(sizeof(data), D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DEFAULT);
		D3D11_SUBRESOURCE_DATA init = { data };
		ComPtr<ID3D11Buffer> b;
		check(g.device->CreateBuffer(&d, &init, &b), "session buffer");
		if (i % 512 == 511) g.native->Flush();
	}
	LONGLONG t5 = Now();
	g.native->Flush();
	printf("heap left by %d buffers, MB median %9.2f\ncreating and releasing a buffer, us median %9.2f\n", resources, ReadMemory().heap_mb - before_resources, Ms(t5 - t4) * 1000 / resources);
}

static void RunCheck(Game &g)
{
	fs::path path = opts("out", "digest.txt");
	require(!_wfopen_s(&digest.out, path.c_str(), L"w"), "digest file");
	digest.device.Reset();
	{
		ComPtr<ID3D11Device> d; g.native->GetDevice(&d);
		digest.device = d;
	}
	digest.active = true;
	const int frames = opt("frames", 12);
	for (int f = 0; f < frames; f++) {
		digest.frame = f; digest.call = 0;
		g.BeginFrame();
		if (f) {
			g.Background(opt("bg", 40), f);
			g.Characters(opt("passes", 2), f);
			g.Compute(opt("disp", 8));
			g.Maps(opt("maps", 20));
		}
		// The keys of the scripts, one after the other, and a reload halfway:
		key_down = f % 2 ? 'A' + (f / 2) % 26 : -1;
		f10_down = f == frames / 2;
		if (opt("analyse", -1) == f) key_down = VK_F8;
		fprintf(digest.out, "%d image %08x depth-of-calls %d\n", f, digest.ReadBuffer(g.native.Get(), g.back.Get()), digest.call);
		g.NextTick();
		g.Present();
		f10_down = false;
	}
	key_down = -1;
	// Published by the runtime at most four times a second of its clock:
	HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Local\\QAQR.Activity.v1.515151");
	if (mapping) {
		for (int i = 0; i < 40; i++) { g.NextTick(); g.Present(); }
		auto view = (DWORD*)MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
		require(view != nullptr, "variable channel");
		for (DWORD i = 0; i < view[5]; i++) fprintf(digest.out, "var m%u %08x %.9g\n", i, view[6 + i], *(float*)&view[6 + i]);
		printf("variables %u\n", view[5]);
	}
	for (auto &c : digest.counts) printf("%s %u\n", c.first.c_str(), c.second);
	digest.active = false;
	fclose(digest.out);
}

int main(int argc, char **argv)
{
	try {
		require(argc >= 2, "usage: bench <mode> key=value...");
		std::string mode = argv[1];
		for (int i = 2; i < argc; i++) { std::string a = argv[i]; auto e = a.find('='); require(e != a.npos, "bad option " + a); options[a.substr(0, e)] = a.substr(e + 1); }
		QueryPerformanceFrequency(&clock_rate);
		HDESK desktop = CreateDesktopW((L"MiraBench" + std::to_wstring(GetCurrentProcessId())).c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
		require(desktop && SetThreadDesktop(desktop), "desktop");
		if (opt("affinity", 1)) { SetThreadAffinityMask(GetCurrentThread(), 1ull << opt("core", 4)); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); }
		Game g;
		g.scene.Load("scene.txt");
		LONGLONG t0 = Now();
		options["mode"] = mode;
		g.Create(mode == "native");
		LONGLONG t1 = Now();
		if (mode == "check") { QueryPerformanceCounter(&fake_clock); fake_clock.QuadPart -= fake_clock.QuadPart % clock_rate.QuadPart; use_fake_clock = true; g.NextTick(opt("clock", 40) * 1000.0); }
		if (mode == "load") RunLoad(g, t1 - t0);
		else if (mode == "control") RunControl(g);
		else if (mode == "frame" || mode == "native") {
			no_present = true; no_draws = true;
			g.Present();
			clock_offset = opt("skip", 60) * clock_rate.QuadPart;
			RunFrames(g);
			PrintMemory("after the frames");
		}
		else if (mode == "check") RunCheck(g);
		else if (mode == "session") RunSession(g);
		else throw std::runtime_error("unknown mode");
		fflush(stdout);
		TerminateProcess(GetCurrentProcess(), 0); // The device is not torn down: that is not what is tested
	} catch (const std::exception &e) {
		printf("FAIL %s\n", e.what());
		fflush(stdout);
		TerminateProcess(GetCurrentProcess(), 1);
	}
}
