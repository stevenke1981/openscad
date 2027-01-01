#include "partition.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>  // IWYU pragma: keep
#include <libloaderapi.h>
#include <minwindef.h>
#endif

namespace scadagent::eda {
namespace {
using Grid = std::vector<double>;
std::size_t pos(int x, int y, int z, int nx, int ny)
{
  return (static_cast<std::size_t>(z) * ny + y) * nx + x;
}
struct Slab {
  int first = 0, count = 0;
  std::size_t deviceIndex = 0;
  std::string name = "CPU virtual slab";
  Grid old, next;
};
void exchange(std::vector<Slab>& ss, int nx, int ny)
{
  const std::size_t plane = static_cast<std::size_t>(nx) * ny;
  for (std::size_t i = 0; i < ss.size(); ++i) {
    if (i)
      std::copy_n(ss[i - 1].old.begin() + static_cast<std::ptrdiff_t>(ss[i - 1].count * plane), plane,
                  ss[i].old.begin());
    if (i + 1 < ss.size())
      std::copy_n(ss[i + 1].old.begin() + static_cast<std::ptrdiff_t>(plane), plane,
                  ss[i].old.begin() + static_cast<std::ptrdiff_t>((ss[i].count + 1) * plane));
  }
}
double cpuStep(Slab& s, int nx, int ny, int sx, int sy, int sz, double value)
{
  const std::size_t plane = static_cast<std::size_t>(nx) * ny;
  double residual = 0;
  std::ranges::fill(s.next, 0.0);
  for (int lz = 1; lz <= s.count; ++lz) {
    const int z = s.first + lz - 1;
    for (int y = 1; y < ny - 1; ++y)
      for (int x = 1; x < nx - 1; ++x) {
        const auto q = pos(x, y, lz, nx, ny);
        const double v = x == sx && y == sy && z == sz
                           ? value
                           : (s.old[q - 1] + s.old[q + 1] + s.old[q - nx] + s.old[q + nx] +
                              s.old[q - plane] + s.old[q + plane]) /
                               6.0;
        s.next[q] = v;
        residual = std::max(residual, std::abs(v - s.old[q]));
      }
  }
  return residual;
}

#ifdef _WIN32
using I = int;
using U = unsigned;
using UL = unsigned long long;
using Platform = void *;
using Device = void *;
using Context = void *;
using Queue = void *;
using Program = void *;
using Kernel = void *;
using Mem = void *;
constexpr U deviceGpu = 4, deviceName = 0x102B, fp64Key = 0x1032;
const char *source = R"CLC(
#ifdef cl_khr_fp64
#pragma OPENCL EXTENSION cl_khr_fp64 : enable
#elif defined(cl_amd_fp64)
#pragma OPENCL EXTENSION cl_amd_fp64 : enable
#endif
__kernel void step(__global const double* a,__global double* b,int nx,int ny,int nz,int first,
                   int sx,int sy,int sz,double value){
 int q=get_global_id(0),p=nx*ny,n=nx*ny*nz;if(q>=n)return;int x=q%nx,y=(q/nx)%ny,lz=q/p,z=first+lz-1;
 if(lz==0||lz==nz-1||x==0||x==nx-1||y==0||y==ny-1){b[q]=0;return;}
 if(x==sx&&y==sy&&z==sz){b[q]=value;return;}
 b[q]=(a[q-1]+a[q+1]+a[q-nx]+a[q+nx]+a[q-p]+a[q+p])/6.0;
})CLC";
struct OpenCl {
  HMODULE lib = nullptr;
  Context ctx = nullptr;
  Queue queue = nullptr;
  Program prog = nullptr;
  Kernel k = nullptr;
  Mem a = nullptr, b = nullptr;
  std::string name;
  using Platforms = I(__cdecl *)(U, Platform *, U *);
  using Devices = I(__cdecl *)(Platform, UL, U, Device *, U *);
  using Info = I(__cdecl *)(Device, U, std::size_t, void *, std::size_t *);
  using Ctx = Context(__cdecl *)(const intptr_t *, U, const Device *,
                                 void(__cdecl *)(const char *, const void *, std::size_t, void *),
                                 void *, I *);
  using CQueue = Queue(__cdecl *)(Context, Device, UL, I *);
  using CProg = Program(__cdecl *)(Context, U, const char **, const std::size_t *, I *);
  using Build = I(__cdecl *)(Program, U, const Device *, const char *, void *, void *);
  using BuildInfo = I(__cdecl *)(Program, Device, U, std::size_t, void *, std::size_t *);
  using CKernel = Kernel(__cdecl *)(Program, const char *, I *);
  using CMem = Mem(__cdecl *)(Context, UL, std::size_t, void *, I *);
  using Write = I(__cdecl *)(Queue, Mem, U, std::size_t, std::size_t, const void *, U, const void *,
                             void *);
  using Read = I(__cdecl *)(Queue, Mem, U, std::size_t, std::size_t, void *, U, const void *, void *);
  using Arg = I(__cdecl *)(Kernel, U, std::size_t, const void *);
  using Run = I(__cdecl *)(Queue, Kernel, U, const std::size_t *, const std::size_t *,
                           const std::size_t *, U, const void *, void *);
  using RelMem = I(__cdecl *)(Mem);
  using RelKernel = I(__cdecl *)(Kernel);
  using RelProg = I(__cdecl *)(Program);
  using RelQueue = I(__cdecl *)(Queue);
  using RelCtx = I(__cdecl *)(Context);
  Platforms platforms{};
  Devices devicesFn{};
  Info info{};
  Ctx createCtx{};
  CQueue createQueue{};
  CProg createProg{};
  Build build{};
  BuildInfo buildInfo{};
  CKernel createKernel{};
  CMem createMem{};
  Write write{};
  Read read{};
  Arg arg{};
  Run run{};
  RelMem relMem{};
  RelKernel relKernel{};
  RelProg relProg{};
  RelQueue relQueue{};
  RelCtx relCtx{};
  template <class T>
  void load(T& dst, const char *n)
  {
    FARPROC p = GetProcAddress(lib, n);
    if (!p) throw std::runtime_error(std::string("Missing OpenCL ") + n);
    static_assert(sizeof(dst) == sizeof(p));
    dst = reinterpret_cast<T>(reinterpret_cast<void (*)()>(p));
  }
  static void check(I e, const char *op)
  {
    if (e) throw std::runtime_error(std::string(op) + " OpenCL error " + std::to_string(e));
  }
  static std::vector<std::pair<Device, std::string>> list()
  {
    // Device IDs must outlive enumeration and remain valid while contexts are created.
    struct Library {
      HMODULE handle = LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      ~Library()
      {
        if (handle) FreeLibrary(handle);
      }
    };
    static const Library loader;
    const auto library = loader.handle;
    if (!library) return {};
    auto const cast = []<class T>(FARPROC p) {
      return reinterpret_cast<T>(reinterpret_cast<void (*)()>(p));
    };
    auto gp = cast.operator()<Platforms>(GetProcAddress(library, "clGetPlatformIDs"));
    auto gd = cast.operator()<Devices>(GetProcAddress(library, "clGetDeviceIDs"));
    auto gi = cast.operator()<Info>(GetProcAddress(library, "clGetDeviceInfo"));
    std::vector<std::pair<Device, std::string>> out;
    if (gp && gd && gi) {
      U pc = 0;
      if (!gp(0, nullptr, &pc) && pc) {
        std::vector<Platform> ps(pc);
        if (!gp(pc, ps.data(), nullptr))
          for (auto p : ps) {
            U dc = 0;
            if (gd(p, deviceGpu, 0, nullptr, &dc) || !dc) continue;
            std::vector<Device> ds(dc);
            if (gd(p, deviceGpu, dc, ds.data(), nullptr)) continue;
            for (auto d : ds) {
              UL fp = 0;
              if (gi(d, fp64Key, sizeof(fp), &fp, nullptr) || !fp) continue;
              std::size_t n = 0;
              gi(d, deviceName, 0, nullptr, &n);
              std::string s(n ? n : 1, '\0');
              if (n) gi(d, deviceName, n, s.data(), nullptr);
              while (!s.empty() && s.back() == '\0') s.pop_back();
              out.emplace_back(d, s);
            }
          }
      }
    }
    return out;
  }
  explicit OpenCl(Device d)
  {
    lib = LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) throw std::runtime_error("OpenCL.dll is unavailable");
#define L(f, n) load(f, n)
    L(platforms, "clGetPlatformIDs");
    L(devicesFn, "clGetDeviceIDs");
    L(info, "clGetDeviceInfo");
    L(createCtx, "clCreateContext");
    L(createQueue, "clCreateCommandQueue");
    L(createProg, "clCreateProgramWithSource");
    L(build, "clBuildProgram");
    L(buildInfo, "clGetProgramBuildInfo");
    L(createKernel, "clCreateKernel");
    L(createMem, "clCreateBuffer");
    L(write, "clEnqueueWriteBuffer");
    L(read, "clEnqueueReadBuffer");
    L(arg, "clSetKernelArg");
    L(run, "clEnqueueNDRangeKernel");
    L(relMem, "clReleaseMemObject");
    L(relKernel, "clReleaseKernel");
    L(relProg, "clReleaseProgram");
    L(relQueue, "clReleaseCommandQueue");
    L(relCtx, "clReleaseContext");
#undef L
    I e = 0;
    ctx = createCtx(nullptr, 1, &d, nullptr, nullptr, &e);
    check(e, "clCreateContext");
    queue = createQueue(ctx, d, 0, &e);
    check(e, "clCreateCommandQueue");
    const std::size_t n = std::char_traits<char>::length(source);
    prog = createProg(ctx, 1, &source, &n, &e);
    check(e, "clCreateProgramWithSource");
    e = build(prog, 1, &d, "", nullptr, nullptr);
    if (e) {
      std::size_t z = 0;
      buildInfo(prog, d, 0x1183, 0, nullptr, &z);
      std::string log(z ? z : 1, '\0');
      if (z) buildInfo(prog, d, 0x1183, z, log.data(), nullptr);
      throw std::runtime_error("OpenCL Jacobi build failed: " + log);
    }
    k = createKernel(prog, "step", &e);
    check(e, "clCreateKernel");
    std::size_t z = 0;
    info(d, deviceName, 0, nullptr, &z);
    name.assign(z ? z : 1, '\0');
    if (z) info(d, deviceName, z, name.data(), nullptr);
    while (!name.empty() && name.back() == '\0') name.pop_back();
  }
  ~OpenCl()
  {
    if (a) relMem(a);
    if (b) relMem(b);
    if (k) relKernel(k);
    if (prog) relProg(prog);
    if (queue) relQueue(queue);
    if (ctx) relCtx(ctx);
    if (lib) FreeLibrary(lib);
  }
  void prepare(std::size_t n)
  {
    I e = 0;
    a = createMem(ctx, 1, n * sizeof(double), nullptr, &e);
    check(e, "clCreateBuffer");
    b = createMem(ctx, 1, n * sizeof(double), nullptr, &e);
    check(e, "clCreateBuffer");
  }
  void launch(const Grid& in, int nx, int ny, int nz, int first, int sx, int sy, int sz, double v)
  {
    check(write(queue, a, 1, 0, in.size() * sizeof(double), in.data(), 0, nullptr, nullptr),
          "clEnqueueWriteBuffer");
    auto const set = [&](U i, std::size_t n, const void *p) {
      check(arg(k, i, n, p), "clSetKernelArg");
    };
    set(0, sizeof(a), static_cast<const void *>(&a));
    set(1, sizeof(b), static_cast<const void *>(&b));
    set(2, sizeof(nx), &nx);
    set(3, sizeof(ny), &ny);
    set(4, sizeof(nz), &nz);
    set(5, sizeof(first), &first);
    set(6, sizeof(sx), &sx);
    set(7, sizeof(sy), &sy);
    set(8, sizeof(sz), &sz);
    set(9, sizeof(v), &v);
    std::size_t const global = in.size();
    check(run(queue, k, 1, nullptr, &global, nullptr, 0, nullptr, nullptr), "clEnqueueNDRangeKernel");
  }
  void fetch(Grid& out)
  {
    check(read(queue, b, 1, 0, out.size() * sizeof(double), out.data(), 0, nullptr, nullptr),
          "clEnqueueReadBuffer");
  }
};
#endif

Json execute(const Json& a)
{
  const int nx = a.at("nx").get<int>(), ny = a.at("ny").get<int>(), nz = a.at("nz").get<int>();
  const int limit = a.at("iterations").get<int>();
  const double tolerance = a.at("tolerance").get<double>();
  const auto& src = a.at("source");
  const auto& index = src.at("index");
  const int sx = index.at(0).get<int>(), sy = index.at(1).get<int>(), sz = index.at(2).get<int>();
  const double value = src.at("value").get<double>();
  if (nx < 3 || ny < 3 || nz < 3 || nx > 80 || ny > 80 || nz > 80 ||
      static_cast<std::int64_t>(nx) * ny * nz > 1000000)
    throw std::invalid_argument("grid dimensions must be 3..80 with at most 1000000 cells");
  if (limit < 1 || limit > 5000 || static_cast<std::int64_t>(nx) * ny * nz * limit > 100000000)
    throw std::invalid_argument("iterations must be 1..5000 and cells*iterations at most 100000000");
  if (!std::isfinite(tolerance) || tolerance <= 0 || tolerance > 1)
    throw std::invalid_argument("tolerance must be finite and in (0,1]");
  if (!std::isfinite(value) || sx <= 0 || sx >= nx - 1 || sy <= 0 || sy >= ny - 1 || sz <= 0 ||
      sz >= nz - 1)
    throw std::invalid_argument("source must have a finite value and an interior index");
  const std::string backend = a.value("backend", std::string("auto"));
  if (backend != "auto" && backend != "cpu" && backend != "opencl")
    throw std::invalid_argument("backend must be auto, cpu, or opencl");
  std::vector<std::pair<void *, std::string>> devices;
#ifdef _WIN32
  if (backend != "cpu")
    for (auto [d, n] : OpenCl::list()) devices.emplace_back(d, std::move(n));
#endif
  const bool gpu = backend == "opencl" || (backend == "auto" && !devices.empty());
  if (gpu && devices.empty())
    throw std::runtime_error("OpenCL backend requested but no FP64 GPU devices are available");
  std::vector<std::size_t> selected;
  if (gpu) {
    if (a.contains("deviceIndices"))
      for (const auto& d : a.at("deviceIndices")) selected.push_back(d.get<std::size_t>());
    else
      for (std::size_t i = 0; i < devices.size(); ++i) selected.push_back(i);
    if (selected.empty()) throw std::invalid_argument("deviceIndices must select at least one GPU");
    std::set<std::size_t> unique;
    for (auto const i : selected)
      if (i >= devices.size() || !unique.insert(i).second)
        throw std::invalid_argument("deviceIndices must be unique valid OpenCL indices");
  }
  const int count = gpu ? static_cast<int>(selected.size()) : a.value("slabs", 1);
  if (count < 1 || count > nz - 2) throw std::invalid_argument("slabs must be between 1 and nz-2");
  if (gpu && a.contains("slabs") && a.at("slabs").get<int>() != count)
    throw std::invalid_argument("OpenCL slab count must equal selected device count");
  std::vector<Slab> slabs(static_cast<std::size_t>(count));
  const int base = (nz - 2) / count, extra = (nz - 2) % count;
  int first = 1;
  for (int i = 0; i < count; ++i) {
    auto& s = slabs[static_cast<std::size_t>(i)];
    s.first = first;
    s.count = base + (i < extra ? 1 : 0);
    first += s.count;
    s.old.assign(static_cast<std::size_t>(s.count + 2) * nx * ny, 0.0);
    s.next = s.old;
    if (gpu) {
      s.deviceIndex = selected[static_cast<std::size_t>(i)];
      s.name = devices[s.deviceIndex].second;
    }
  }
#ifdef _WIN32
  std::vector<std::unique_ptr<OpenCl>> engines;
  if (gpu)
    for (std::size_t i = 0; i < slabs.size(); ++i) {
      auto e = std::make_unique<OpenCl>(static_cast<Device>(devices[selected[i]].first));
      e->prepare(slabs[i].old.size());
      engines.push_back(std::move(e));
    }
#endif
  double residual = std::numeric_limits<double>::infinity();
  int done = 0;
  for (; done < limit; ++done) {
    exchange(slabs, nx, ny);
    residual = 0;
    for (std::size_t i = 0; i < slabs.size(); ++i) {
      auto& s = slabs[i];
#ifdef _WIN32
      if (gpu) {
        engines[i]->launch(s.old, nx, ny, s.count + 2, s.first, sx, sy, sz, value);
      } else
#endif
      {
        if (!gpu) residual = std::max(residual, cpuStep(s, nx, ny, sx, sy, sz, value));
      }
    }
#ifdef _WIN32
    if (gpu)
      for (std::size_t i = 0; i < slabs.size(); ++i) {
        auto& s = slabs[i];
        engines[i]->fetch(s.next);
        for (int lz = 1; lz <= s.count; ++lz)
          for (int y = 1; y < ny - 1; ++y)
            for (int x = 1; x < nx - 1; ++x) {
              auto const q = pos(x, y, lz, nx, ny);
              residual = std::max(residual, std::abs(s.next[q] - s.old[q]));
            }
      }
#endif
    for (auto& s : slabs) s.old.swap(s.next);
    if (residual <= tolerance) {
      ++done;
      break;
    }
  }
  Json potential = Json::array();
  const int sliceZ = nz / 2;
  Json slice = Json::array();
  for (int z = 0; z < nz; ++z) {
    Json plane = Json::array();
    for (int y = 0; y < ny; ++y) {
      Json row = Json::array();
      for (int x = 0; x < nx; ++x) {
        double v = 0;
        if (x > 0 && x < nx - 1 && y > 0 && y < ny - 1 && z > 0 && z < nz - 1) {
          auto const it = std::ranges::find_if(
            slabs, [&](const Slab& s) { return z >= s.first && z < s.first + s.count; });
          if (it != slabs.end()) v = it->old[pos(x, y, z - it->first + 1, nx, ny)];
        }
        row.push_back(v);
      }
      plane.push_back(std::move(row));
    }
    if (z == sliceZ) slice = plane;
    potential.push_back(std::move(plane));
  }
  Json slabInfo = Json::array(), used = Json::array();
  for (const auto& s : slabs) {
    slabInfo.push_back({{"zStart", s.first},
                        {"zCount", s.count},
                        {"haloPlanes", 2},
                        {"deviceIndex", s.deviceIndex},
                        {"device", s.name}});
    used.push_back({{"index", s.deviceIndex}, {"name", s.name}});
  }
  const bool converged = residual <= tolerance;
  return {{"valid", converged},
          {"backend", gpu ? "opencl" : "cpu"},
          {"devices", used},
          {"partitionAxis", "z"},
          {"haloExchange", "host"},
          {"slabs", slabInfo},
          {"nx", nx},
          {"ny", ny},
          {"nz", nz},
          {"iterations", done},
          {"residual", residual},
          {"converged", residual <= tolerance},
          {"potential", potential},
          {"fieldSlice", {{"values", slice}, {"units", "V"}, {"zIndex", sliceZ}}}};
}
}  // namespace

Json partition(const Json& args)
{
  try {
    return execute(args);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string("partition: ") + e.what());
  }
}
}  // namespace scadagent::eda
