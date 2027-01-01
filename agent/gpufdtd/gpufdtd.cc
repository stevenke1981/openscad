#include "gpufdtd.h"
#include "../fdtd/fdtd.h"
#include "../absorber/absorber.h"
#include "../cpml/cpml.h"
#include "agent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>

#include <exception>
#include <memory>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>  // IWYU pragma: keep
#include <minwindef.h>
#include <libloaderapi.h>
#endif

namespace scadagent::eda {
namespace {
#ifdef _WIN32
constexpr double c0 = 299792458.0, mu0 = 1.25663706212e-6, eps0 = 1.0 / (mu0 * c0 * c0);
constexpr double pi = std::numbers::pi;
constexpr std::size_t gpu_cells = 2000000, gpu_steps = 100000, gpu_work = 1000000000;
using C = std::complex<double>;

using ci = int;
using cu = unsigned;
using cul = unsigned long long;
using platform = void *;
using device = void *;
using context = void *;
using queue = void *;
using program = void *;
using kernel = void *;
using mem = void *;
using event = void *;
constexpr cu device_gpu = 4, mem_readwrite = 1, mem_readonly = 4, mem_copy = 32u;
constexpr cu device_name = 0x102B, program_log = 0x1183;
constexpr ci success = 0;

struct Runtime {
  HMODULE lib = nullptr;
  using GetPlatforms = ci(__cdecl *)(cu, platform *, cu *);
  using GetDevices = ci(__cdecl *)(platform, cul, cu, device *, cu *);
  using GetInfo = ci(__cdecl *)(device, cu, std::size_t, void *, std::size_t *);
  using CreateContext = context(__cdecl *)(const intptr_t *, cu, const device *,
                                           void(__cdecl *)(const char *, const void *, std::size_t,
                                                           void *),
                                           void *, ci *);
  using CreateQueue = queue(__cdecl *)(context, device, cul, ci *);
  using CreateProgram = program(__cdecl *)(context, cu, const char **, const std::size_t *, ci *);
  using BuildProgram = ci(__cdecl *)(program, cu, const device *, const char *,
                                     void(__cdecl *)(program, void *), void *);
  using ProgramInfo = ci(__cdecl *)(program, device, cu, std::size_t, void *, std::size_t *);
  using CreateKernel = kernel(__cdecl *)(program, const char *, ci *);
  using CreateBuffer = mem(__cdecl *)(context, cul, std::size_t, void *, ci *);
  using SetArg = ci(__cdecl *)(kernel, cu, std::size_t, const void *);
  using Enqueue = ci(__cdecl *)(queue, kernel, cu, const std::size_t *, const std::size_t *,
                                const std::size_t *, cu, const event *, event *);
  using ReadBuffer = ci(__cdecl *)(queue, mem, cu, std::size_t, std::size_t, void *, cu, const event *,
                                   event *);
  using Finish = ci(__cdecl *)(queue);
  using ReleaseMem = ci(__cdecl *)(mem);
  using ReleaseKernel = ci(__cdecl *)(kernel);
  using ReleaseProgram = ci(__cdecl *)(program);
  using ReleaseQueue = ci(__cdecl *)(queue);
  using ReleaseContext = ci(__cdecl *)(context);
  GetPlatforms getPlatforms{};
  GetDevices getDevices{};
  GetInfo getInfo{};
  CreateContext createContext{};
  CreateQueue createQueue{};
  CreateProgram createProgram{};
  BuildProgram buildProgram{};
  ProgramInfo programInfo{};
  CreateKernel createKernel{};
  CreateBuffer createBuffer{};
  SetArg setArg{};
  Enqueue enqueue{};
  ReadBuffer readBuffer{};
  Finish finish{};
  ReleaseMem releaseMem{};
  ReleaseKernel releaseKernel{};
  ReleaseProgram releaseProgram{};
  ReleaseQueue releaseQueue{};
  ReleaseContext releaseContext{};
  platform plat = nullptr;
  device dev = nullptr;
  context ctx = nullptr;
  queue q = nullptr;
  program prog = nullptr;
  kernel kh = nullptr, ke = nullptr, kp = nullptr;
  std::string name;
  std::vector<mem> buffers;
  ~Runtime()
  {
    for (auto b : buffers)
      if (b) releaseMem(b);
    if (kp) releaseKernel(kp);
    if (ke) releaseKernel(ke);
    if (kh) releaseKernel(kh);
    if (prog) releaseProgram(prog);
    if (q) releaseQueue(q);
    if (ctx) releaseContext(ctx);
    if (lib) FreeLibrary(lib);
  }
  template <class T>
  void symbol(T& out, const char *n)
  {
    FARPROC p = GetProcAddress(lib, n);
    if (!p) throw std::runtime_error(std::string("OpenCL runtime is missing ") + n);
    static_assert(sizeof(out) == sizeof(p));
    out = reinterpret_cast<T>(reinterpret_cast<void (*)()>(p));
  }
  Runtime()
  {
    lib = LoadLibraryExW(L"OpenCL.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!lib) throw std::runtime_error("OpenCL.dll is unavailable");
    symbol(getPlatforms, "clGetPlatformIDs");
    symbol(getDevices, "clGetDeviceIDs");
    symbol(getInfo, "clGetDeviceInfo");
    symbol(createContext, "clCreateContext");
    symbol(createQueue, "clCreateCommandQueue");
    symbol(createProgram, "clCreateProgramWithSource");
    symbol(buildProgram, "clBuildProgram");
    symbol(programInfo, "clGetProgramBuildInfo");
    symbol(createKernel, "clCreateKernel");
    symbol(createBuffer, "clCreateBuffer");
    symbol(setArg, "clSetKernelArg");
    symbol(enqueue, "clEnqueueNDRangeKernel");
    symbol(readBuffer, "clEnqueueReadBuffer");
    symbol(finish, "clFinish");
    symbol(releaseMem, "clReleaseMemObject");
    symbol(releaseKernel, "clReleaseKernel");
    symbol(releaseProgram, "clReleaseProgram");
    symbol(releaseQueue, "clReleaseCommandQueue");
    symbol(releaseContext, "clReleaseContext");
  }
  std::vector<std::pair<device, std::string>> devices()
  {
    cu pc = 0;
    ci const e = getPlatforms(0, nullptr, &pc);
    if (e != success || pc == 0) return {};
    std::vector<platform> ps(pc);
    if (getPlatforms(pc, ps.data(), nullptr) != success) return {};
    std::vector<std::pair<device, std::string>> out;
    for (platform p : ps) {
      cu dc = 0;
      if (getDevices(p, device_gpu, 0, nullptr, &dc) != success || dc == 0) continue;
      std::vector<device> ds(dc);
      if (getDevices(p, device_gpu, dc, ds.data(), nullptr) != success) continue;
      for (device d : ds) {
        constexpr cu doubleFpConfig = 0x1032;
        cul fp64 = 0;
        if (getInfo(d, doubleFpConfig, sizeof(fp64), &fp64, nullptr) != success || fp64 == 0) continue;
        std::size_t len = 0;
        getInfo(d, device_name, 0, nullptr, &len);
        std::string s(len ? len : 1, '\0');
        if (len) getInfo(d, device_name, len, s.data(), nullptr);
        while (!s.empty() && s.back() == '\0') s.pop_back();
        out.emplace_back(d, s);
        if (!plat) {
          plat = p;
          dev = d;
          name = s;
        }
      }
    }
    return out;
  }
  void check(ci e, const char *what)
  {
    if (e != success)
      throw std::runtime_error(std::string(what) + " failed with OpenCL error " + std::to_string(e));
  }
  mem buffer(cul flags, std::size_t bytes, void *ptr = nullptr)
  {
    ci e = 0;
    mem b = createBuffer(ctx, flags, bytes, ptr, &e);
    check(e, "clCreateBuffer");
    buffers.push_back(b);
    return b;
  }
  void arg(kernel k, cu i, std::size_t size, const void *p)
  {
    check(setArg(k, i, size, p), "clSetKernelArg");
  }
  template <class T>
  void arg(kernel k, cu i, const T& v)
  {
    arg(k, i, sizeof(T), static_cast<const void *>(&v));
  }
  void run(kernel k, std::size_t n)
  {
    check(enqueue(q, k, 1, nullptr, &n, nullptr, 0, nullptr, nullptr), "clEnqueueNDRangeKernel");
  }
  void read(mem b, void *data, std::size_t size)
  {
    check(readBuffer(q, b, 1, 0, size, data, 0, nullptr, nullptr), "clEnqueueReadBuffer");
  }
};
#endif

#ifdef _WIN32
const char *kernel_source = R"CLC(
#pragma OPENCL EXTENSION cl_khr_fp64 : enable
inline int at(int i,int j,int k,int nx,int ny){return (k*ny+j)*nx+i;}
inline double corr(double d,int q,int cp,__global const double* b,__global const double* c,__global const double* kap,__global double* psi){if(!cp)return d;psi[q]=b[q]*psi[q]+c[q]*d;return d/kap[q]+psi[q];}
__kernel void hstep(__global double* ex,__global double* ey,__global double* ez,__global double* hx,__global double* hy,__global double* hz,int nx,int ny,int nz,double dx,double dy,double dz,double dt,int cp,__global const double* bx,__global const double* cx,__global const double* kx,__global const double* by,__global const double* cy,__global const double* ky,__global const double* bz,__global const double* cz,__global const double* kz,__global double* p0,__global double* p1,__global double* p2,__global double* p3,__global double* p4,__global double* p5){
 int q=get_global_id(0),n=nx*ny*nz;if(q>=n)return;int i=q%nx,j=(q/nx)%ny,k=q/(nx*ny);double d0=0,d1=0,d2=0,d3=0,d4=0,d5=0;if(j<ny-1&&k<nz-1){d0=corr((ey[at(i,j,k+1,nx,ny)]-ey[q])/dz,q,cp,bz,cz,kz,p0);d1=corr((ez[at(i,j+1,k,nx,ny)]-ez[q])/dy,q,cp,by,cy,ky,p1);}if(i<nx-1&&k<nz-1){d2=corr((ez[at(i+1,j,k,nx,ny)]-ez[q])/dx,q,cp,bx,cx,kx,p2);d3=corr((ex[at(i,j,k+1,nx,ny)]-ex[q])/dz,q,cp,bz,cz,kz,p3);}if(i<nx-1&&j<ny-1){d4=corr((ex[at(i,j+1,k,nx,ny)]-ex[q])/dy,q,cp,by,cy,ky,p4);d5=corr((ey[at(i+1,j,k,nx,ny)]-ey[q])/dx,q,cp,bx,cx,kx,p5);}
 if(j<ny-1&&k<nz-1)hx[q]+=dt/1.25663706212e-6*(d0-d1);if(i<nx-1&&k<nz-1)hy[q]+=dt/1.25663706212e-6*(d2-d3);if(i<nx-1&&j<ny-1)hz[q]+=dt/1.25663706212e-6*(d4-d5);
}
__kernel void estep(__global double* ex,__global double* ey,__global double* ez,__global double* hx,__global double* hy,__global double* hz,__global const double* er,__global const double* sig,__global const uchar* pec,int nx,int ny,int nz,double dx,double dy,double dz,double dt,int src,int sc,double wave,int cp,__global const double* bx,__global const double* cx,__global const double* kx,__global const double* by,__global const double* cy,__global const double* ky,__global const double* bz,__global const double* cz,__global const double* kz,__global double* p6,__global double* p7,__global double* p8,__global double* p9,__global double* p10,__global double* p11){
 int q=get_global_id(0),n=nx*ny*nz;if(q>=n)return;int i=q%nx,j=(q/nx)%ny,k=q/(nx*ny);double s=sig[q]*dt/(2*8.8541878128e-12*er[q]),ca=(1-s)/(1+s),cb=(dt/(8.8541878128e-12*er[q]))/(1+s);
 double d6=0,d7=0,d8=0,d9=0,d10=0,d11=0;if(k>0&&k<nz-1&&j>0&&j<ny-1){d6=corr((hz[q]-hz[at(i,j-1,k,nx,ny)])/dy,q,cp,by,cy,ky,p6);d7=corr((hy[q]-hy[at(i,j,k-1,nx,ny)])/dz,q,cp,bz,cz,kz,p7);}if(k>0&&k<nz-1&&i>0&&i<nx-1){d8=corr((hx[q]-hx[at(i,j,k-1,nx,ny)])/dz,q,cp,bz,cz,kz,p8);d9=corr((hz[q]-hz[at(i-1,j,k,nx,ny)])/dx,q,cp,bx,cx,kx,p9);}if(j>0&&j<ny-1&&i>0&&i<nx-1){d10=corr((hy[q]-hy[at(i-1,j,k,nx,ny)])/dx,q,cp,bx,cx,kx,p10);d11=corr((hx[q]-hx[at(i,j-1,k,nx,ny)])/dy,q,cp,by,cy,ky,p11);}
 if(k>0&&k<nz-1&&j>0&&j<ny-1){if(pec[q])ex[q]=0;else ex[q]=ca*ex[q]+cb*(d6-d7);}if(k>0&&k<nz-1&&i>0&&i<nx-1){if(pec[q])ey[q]=0;else ey[q]=ca*ey[q]+cb*(d8-d9);}if(j>0&&j<ny-1&&i>0&&i<nx-1){if(pec[q])ez[q]=0;else ez[q]=ca*ez[q]+cb*(d10-d11);}if(q==src){if(sc==0)ex[q]+=wave;else if(sc==1)ey[q]+=wave;else ez[q]+=wave;}
}
__kernel void probe(__global const double* ex,__global const double* ey,__global const double* ez,__global double* out,int q,int comp,int step){if(get_global_id(0)==0)out[step]=comp==0?ex[q]:comp==1?ey[q]:ez[q];}
)CLC";

#endif
}  // namespace

Json gpufdtd(const Json& input)
{
  if (!input.is_object()) throw std::invalid_argument("gpufdtd arguments must be an object");
  const std::string action = input.value("action", std::string("run"));
  const std::string backend = input.value("backend", std::string("auto"));
  if (action != "run" && action != "devices")
    throw std::invalid_argument("action must be run or devices");
  if (backend != "cpu" && backend != "opencl" && backend != "auto")
    throw std::invalid_argument("backend must be cpu, opencl, or auto");
  auto const run_cpu = [&]() {
    Json cpu = input;
    cpu.erase("backend");
    cpu.erase("action");
    cpu.erase("deviceIndex");
    auto r = fdtd(cpu);
    r["backend"] = "cpu";
    r["device"] = "CPU";
    r["deviceIndex"] = nullptr;
    return r;
  };
  if (action == "run" && backend == "cpu") return run_cpu();
#ifdef _WIN32
  std::unique_ptr<Runtime> runtime;
  try {
    runtime = std::make_unique<Runtime>();
  } catch (const std::exception& e) {
    if (action == "devices")
      return Json{{"available", false}, {"devices", Json::array()}, {"reason", e.what()}};
    if (backend == "auto") return run_cpu();
    throw;
  }
  Runtime& rt = *runtime;
  const auto devices = rt.devices();
  if (action == "devices") {
    Json list = Json::array();
    for (const auto& d : devices) list.push_back(Json{{"name", d.second}, {"backend", "opencl"}});
    return Json{{"available", !devices.empty()}, {"devices", std::move(list)}};
  }
  if (backend == "cpu" || devices.empty()) {
    if (backend == "opencl" && devices.empty())
      throw std::runtime_error("No double-precision OpenCL GPU device is available");
    return run_cpu();
  }
  std::size_t deviceIndex = 0;
  if (input.contains("deviceIndex")) {
    const Json& value = input.at("deviceIndex");
    if ((!value.is_number_integer() && !value.is_number_unsigned()) || value.get<long long>() < 0)
      throw std::invalid_argument("deviceIndex must be a nonnegative integer");
    deviceIndex = value.get<std::size_t>();
  }
  if (deviceIndex >= devices.size())
    throw std::invalid_argument("deviceIndex is outside the OpenCL device list");
  rt.dev = devices[deviceIndex].first;
  rt.name = devices[deviceIndex].second;
  if (!rt.dev) throw std::runtime_error("No OpenCL GPU device selected");
  const Json& args = input;
  for (const auto *key : {"nx", "ny", "nz", "steps", "sampleStride"})
    if (args.contains(key) && (!args.at(key).is_number_integer() || args.at(key) < 1))
      throw std::invalid_argument("Grid, steps and stride require positive integers");
  const std::size_t sx = args.at("nx").get<std::size_t>(), sy = args.at("ny").get<std::size_t>(),
                    sz = args.at("nz").get<std::size_t>();
  if (sx < 3 || sy < 3 || sz < 3 || sx > 512 || sy > 512 || sz > 512)
    throw std::invalid_argument("OpenCL dimensions must be 3..512");
  const int nx = static_cast<int>(sx), ny = static_cast<int>(sy), nz = static_cast<int>(sz);
  const std::size_t n = sx * sy * sz;
  if (n > gpu_cells) throw std::invalid_argument("OpenCL FDTD grid exceeds 2M cells");
  const std::size_t steps = args.at("steps").get<std::size_t>();
  if (steps == 0 || steps > gpu_steps || n > gpu_work / steps)
    throw std::invalid_argument("OpenCL FDTD exceeds GPU update budget");
  auto const number = [&](const Json& o, const char *k, double d) {
    if (!o.contains(k)) return d;
    if (!o.at(k).is_number()) throw std::invalid_argument(std::string(k) + " must be numeric");
    double const v = o.at(k).get<double>();
    if (!std::isfinite(v)) throw std::invalid_argument(std::string(k) + " must be finite");
    return v;
  };
  const double dx = number(args, "dxMm", 1.0) * 1e-3, dy = number(args, "dyMm", 1.0) * 1e-3,
               dz = number(args, "dzMm", 1.0) * 1e-3;
  if (nx < 3 || ny < 3 || nz < 3 || nx > 512 || ny > 512 || nz > 512 || steps == 0 || dx <= 0 ||
      dy <= 0 || dz <= 0 || dx > 1 || dy > 1 || dz > 1)
    throw std::invalid_argument("invalid GPU FDTD grid or step count");
  const double cfl = 1.0 / (c0 * std::sqrt(1 / (dx * dx) + 1 / (dy * dy) + 1 / (dz * dz))),
               safety = number(args, "cflSafety", 0.95);
  if (!(safety > 0 && safety <= 1)) throw std::invalid_argument("cflSafety must be in (0,1]");
  const double dt = cfl * safety;
  const std::size_t stride = args.value("sampleStride", std::size_t{1});
  if (stride == 0 || stride > steps) throw std::invalid_argument("sampleStride is invalid");
  const Json ma = args.value("materials", Json::object());
  if (!ma.is_object()) throw std::invalid_argument("materials must be an object");
  std::vector<double> er(n, number(ma, "backgroundEr", 1.0)),
    sig(n, number(ma, "backgroundSigmaSm", 0.0));
  std::vector<unsigned char> pec(n, 0);
  if (er[0] < 1 || er[0] > 100 || sig[0] < 0 || sig[0] > 1e9)
    throw std::invalid_argument("background material is invalid");
  const Json boxes = ma.value("boxes", Json::array());
  if (!boxes.is_array() || boxes.size() > 64) throw std::invalid_argument("invalid material boxes");
  for (const Json& b : boxes) {
    const auto& lo = b.at("min");
    const auto& hi = b.at("max");
    if (!lo.is_array() || !hi.is_array() || lo.size() != 3 || hi.size() != 3)
      throw std::invalid_argument("box min/max must be [i,j,k]");
    const double e = number(b, "er", er[0]), s = number(b, "sigmaSm", 0.0);
    bool const p = b.value("pec", false);
    if (e < 1 || e > 100 || s < 0 || s > 1e9)
      throw std::invalid_argument("material box values are invalid");
    for (int a = 0; a < 3; ++a)
      if (!lo[a].is_number_integer() || !hi[a].is_number_integer() || lo[a] < 0 || hi[a] <= lo[a] ||
          hi[a].get<std::size_t>() > std::array<std::size_t, 3>{sx, sy, sz}[a])
        throw std::invalid_argument("material box index outside grid");
    for (std::size_t k = lo[2].get<std::size_t>(); k < hi[2].get<std::size_t>(); ++k)
      for (std::size_t j = lo[1].get<std::size_t>(); j < hi[1].get<std::size_t>(); ++j)
        for (std::size_t i = lo[0].get<std::size_t>(); i < hi[0].get<std::size_t>(); ++i) {
          auto const q = (k * ny + j) * nx + i;
          er[q] = e;
          sig[q] = s;
          pec[q] = static_cast<unsigned char>(p);
        }
  }
  const absorber::Grid absorberGrid{.nx = sx, .ny = sy, .nz = sz};
  const auto boundary = absorber::configure(args, absorberGrid, dx, dy, dz, er[0]);
  absorber::apply(boundary, absorberGrid, dx, dy, dz, er, sig);
  const Json& so = args.at("source");
  const Json& po = args.at("probe");
  auto const vec3 = [](const Json& a) {
    if (!a.is_array() || a.size() != 3) throw std::invalid_argument("index must be [i,j,k]");
    for (const auto& v : a)
      if (!v.is_number_integer() || v < 0 || v > 512)
        throw std::invalid_argument("Index must be a bounded integer");
    return std::array<int, 3>{a[0].get<int>(), a[1].get<int>(), a[2].get<int>()};
  };
  auto si = vec3(so.at("index")), qi = vec3(po.at("index"));
  auto const compid = [](const Json& o) {
    auto const s = o.at("component").get<std::string>();
    if (s == "ex") return 0;
    if (s == "ey") return 1;
    if (s == "ez") return 2;
    throw std::invalid_argument("component must be ex, ey, or ez");
  };
  const int sc = compid(so), pc = compid(po);
  if (si[0] <= 0 || si[1] <= 0 || si[2] <= 0 || si[0] >= nx - 1 || si[1] >= ny - 1 || si[2] >= nz - 1 ||
      qi[0] < 0 || qi[1] < 0 || qi[2] < 0 || qi[0] >= nx || qi[1] >= ny || qi[2] >= nz)
    throw std::invalid_argument("source or probe index is outside the grid");
  const int src = (si[2] * ny + si[1]) * nx + si[0], probeid = (qi[2] * ny + qi[1]) * nx + qi[0];
  const double sf = number(so, "frequencyHz", 0), amp = number(so, "amplitudeVPerM", 1.0),
               cycles = number(so, "pulseWidthCycles", 2.0);
  if (!(sf > 0 && sf < 0.5 / dt) || std::abs(amp) > 1e9 || cycles <= 0 || cycles > 20)
    throw std::invalid_argument("source frequency/pulse is invalid");
  auto cpmlState =
    cpml::configure(args, cpml::Grid{.nx = sx, .ny = sy, .nz = sz}, dx, dy, dz, dt, sf, er[0]);
  if (pec[static_cast<std::size_t>(src)]) throw std::invalid_argument("source may not be placed in PEC");
  if (!args.contains("frequenciesHz") || !args.at("frequenciesHz").is_array() ||
      args.at("frequenciesHz").empty() || args.at("frequenciesHz").size() > 512)
    throw std::invalid_argument("frequenciesHz must contain 1 to 512 entries");
  std::vector<double> freqs;
  for (const auto& v : args.at("frequenciesHz")) {
    if (!v.is_number()) throw std::invalid_argument("frequency entries must be numeric");
    double const f = v.get<double>();
    if (!(f > 0 && f < 0.5 / dt) || !std::isfinite(f) || (!freqs.empty() && f <= freqs.back()))
      throw std::invalid_argument("frequency sweep is invalid or above Nyquist");
    freqs.push_back(f);
  }
  Json reference{
    {"valid", true},
    {"dtS", dt},
    {"cflLimitS", cfl},
    {"steps", steps},
    {"grid",
     Json{
       {"nx", nx}, {"ny", ny}, {"nz", nz}, {"dxMm", dx * 1e3}, {"dyMm", dy * 1e3}, {"dzMm", dz * 1e3}}},
    {"summary", Json{{"sourceFrequencyHz", number(so, "frequencyHz", 0)},
                     {"sampleCount", (steps + stride - 1) / stride},
                     {"materialBoxCount", ma.value("boxes", Json::array()).size()},
                     {"cflSafety", safety}}},
    {"boundary", cpmlState.enabled ? cpml::describe(cpmlState) : absorber::describe(boundary)}};
  ci err = 0;
  rt.ctx = rt.createContext(nullptr, 1, &rt.dev, nullptr, nullptr, &err);
  rt.check(err, "clCreateContext");
  rt.q = rt.createQueue(rt.ctx, rt.dev, 0, &err);
  rt.check(err, "clCreateCommandQueue");
  const char *srcstr = kernel_source;
  std::size_t const srclen = std::char_traits<char>::length(srcstr);
  rt.prog = rt.createProgram(rt.ctx, 1, &srcstr, &srclen, &err);
  rt.check(err, "clCreateProgramWithSource");
  err = rt.buildProgram(rt.prog, 1, &rt.dev, "-cl-std=CL1.2", nullptr, nullptr);
  if (err != success) {
    std::size_t len = 0;
    rt.programInfo(rt.prog, rt.dev, program_log, 0, nullptr, &len);
    std::string log(len, '\0');
    if (len) rt.programInfo(rt.prog, rt.dev, program_log, len, log.data(), nullptr);
    throw std::runtime_error("OpenCL kernel build failed: " + log);
  }
  rt.kh = rt.createKernel(rt.prog, "hstep", &err);
  rt.check(err, "clCreateKernel(hstep)");
  rt.ke = rt.createKernel(rt.prog, "estep", &err);
  rt.check(err, "clCreateKernel(estep)");
  rt.kp = rt.createKernel(rt.prog, "probe", &err);
  rt.check(err, "clCreateKernel(probe)");
  std::array<std::vector<double>, 6> host;
  for (auto& a : host) a.assign(n, 0.0);
  std::array<mem, 6> dev{};
  for (std::size_t i = 0; i < dev.size(); ++i)
    dev[i] = rt.buffer(mem_readwrite | mem_copy, n * sizeof(double), host[i].data());
  mem der = rt.buffer(mem_readonly | mem_copy, n * sizeof(double), er.data()),
      dsig = rt.buffer(mem_readonly | mem_copy, n * sizeof(double), sig.data()),
      dpec = rt.buffer(mem_readonly | mem_copy, n * sizeof(unsigned char), pec.data()),
      dprobe = rt.buffer(mem_readwrite, steps * sizeof(double));
  std::array<mem, 9> dcp{};
  std::array<mem, 12> dpsi{};
  if (cpmlState.enabled) {
    for (std::size_t axis = 0; axis < 3; ++axis) {
      dcp[axis * 3] = rt.buffer(mem_readonly | mem_copy, n * sizeof(double), cpmlState.b[axis].data());
      dcp[axis * 3 + 1] =
        rt.buffer(mem_readonly | mem_copy, n * sizeof(double), cpmlState.c[axis].data());
      dcp[axis * 3 + 2] =
        rt.buffer(mem_readonly | mem_copy, n * sizeof(double), cpmlState.kappa[axis].data());
    }
    for (auto& state : dpsi)
      state = rt.buffer(mem_readwrite | mem_copy, n * sizeof(double), host.front().data());
  } else {
    // Valid placeholder bindings for unused kernel parameters when CPML is off.
    dcp.fill(der);
    dpsi.fill(dev.front());
  }
  const std::size_t global = n;
  std::vector<double> probe_values(steps);
  const std::size_t sample_count = (steps + stride - 1) / stride;
  for (std::size_t step = 0; step < steps; ++step) {
    cu a = 0;
    for (int i = 0; i < 6; ++i) rt.arg(rt.kh, a++, dev[i]);
    rt.arg(rt.kh, a++, nx);
    rt.arg(rt.kh, a++, ny);
    rt.arg(rt.kh, a++, nz);
    rt.arg(rt.kh, a++, dx);
    rt.arg(rt.kh, a++, dy);
    rt.arg(rt.kh, a++, dz);
    rt.arg(rt.kh, a++, dt);
    int const cpflag = cpmlState.enabled ? 1 : 0;
    rt.arg(rt.kh, a++, cpflag);
    for (auto b : dcp) rt.arg(rt.kh, a++, b);
    for (std::size_t i = 0; i < 6; ++i) rt.arg(rt.kh, a++, dpsi[i]);
    rt.run(rt.kh, global);
    const double t = (step + 1) * dt, center = 3 * cycles / sf, width = cycles / sf,
                 u = (t - center) / width,
                 wave = amp * std::sin(2 * pi * sf * (t - center)) * std::exp(-0.5 * u * u);
    a = 0;
    for (int i = 0; i < 6; ++i) rt.arg(rt.ke, a++, dev[i]);
    rt.arg(rt.ke, a++, der);
    rt.arg(rt.ke, a++, dsig);
    rt.arg(rt.ke, a++, dpec);
    rt.arg(rt.ke, a++, nx);
    rt.arg(rt.ke, a++, ny);
    rt.arg(rt.ke, a++, nz);
    rt.arg(rt.ke, a++, dx);
    rt.arg(rt.ke, a++, dy);
    rt.arg(rt.ke, a++, dz);
    rt.arg(rt.ke, a++, dt);
    rt.arg(rt.ke, a++, src);
    rt.arg(rt.ke, a++, sc);
    rt.arg(rt.ke, a++, wave);
    rt.arg(rt.ke, a++, cpflag);
    for (auto b : dcp) rt.arg(rt.ke, a++, b);
    for (std::size_t i = 6; i < 12; ++i) rt.arg(rt.ke, a++, dpsi[i]);
    rt.run(rt.ke, global);
    a = 0;
    rt.arg(rt.kp, a++, dev[0]);
    rt.arg(rt.kp, a++, dev[1]);
    rt.arg(rt.kp, a++, dev[2]);
    rt.arg(rt.kp, a++, dprobe);
    rt.arg(rt.kp, a++, probeid);
    rt.arg(rt.kp, a++, pc);
    int const si_step = static_cast<int>(step);
    rt.arg(rt.kp, a++, si_step);
    rt.run(rt.kp, 1);
  }
  rt.check(rt.finish(rt.q), "clFinish");
  rt.read(dprobe, probe_values.data(), steps * sizeof(double));
  for (int i = 0; i < 6; ++i) rt.read(dev[i], host[i].data(), n * sizeof(double));
  Json samples = Json::array();
  std::vector<C> dft(freqs.size());
  double maxfield = 0;
  for (std::size_t s = 0; s < steps; ++s) {
    double t = (s + 1) * dt, v = probe_values[s];
    maxfield = std::max(maxfield, std::abs(v));
    if (s % stride == 0 || s + 1 == steps) samples.push_back(Json{{"timeS", t}, {"fieldVPerM", v}});
    for (std::size_t j = 0; j < freqs.size(); ++j)
      dft[j] += v * std::exp(C(0, -2 * pi * freqs[j] * t)) * dt;
  }
  Json response = Json::array();
  for (std::size_t j = 0; j < freqs.size(); ++j) {
    double m = std::abs(dft[j]);
    response.push_back(Json{{"frequencyHz", freqs[j]},
                            {"real", dft[j].real()},
                            {"imag", dft[j].imag()},
                            {"magnitude", m},
                            {"db", 20 * std::log10(std::max(m, 1e-300))},
                            {"phaseDeg", std::arg(dft[j]) * 180 / pi}});
  }
  const Json sl = args.value("slice", Json{{"component", "ex"}, {"axis", "z"}, {"index", nz / 2}});
  if (!sl.is_object() || !sl.contains("axis") || !sl.at("axis").is_string() || !sl.contains("index"))
    throw std::invalid_argument("slice requires axis and index");
  std::string const axis = sl.at("axis").get<std::string>();
  if (axis != "x" && axis != "y" && axis != "z") throw std::invalid_argument("slice axis is invalid");
  int const cc = compid(sl);
  if (!sl.at("index").is_number_integer()) throw std::invalid_argument("Slice index must be integral");
  std::size_t const ix = sl.at("index").get<std::size_t>();
  std::size_t const lim = axis == "x" ? sx : axis == "y" ? sy : sz;
  if (ix >= lim) throw std::invalid_argument("slice index is outside the grid");
  const auto& selected = host[cc];
  Json field_slice = Json::array();
  const std::size_t rows = axis == "z" ? ny : nz, cols = axis == "y" ? nx : axis == "z" ? nx : ny;
  for (std::size_t r = 0; r < rows; ++r) {
    Json row = Json::array();
    for (std::size_t c = 0; c < cols; ++c) {
      std::size_t i = 0, j = 0, k = 0;
      if (axis == "z") {
        i = c;
        j = r;
        k = ix;
      } else if (axis == "y") {
        i = c;
        j = ix;
        k = r;
      } else {
        i = ix;
        j = c;
        k = r;
      }
      row.push_back(std::abs(selected[(k * ny + j) * nx + i]));
    }
    field_slice.push_back(std::move(row));
  }
  double energy = 0;
  for (std::size_t q = 0; q < n; ++q)
    energy += 0.5 * eps0 * er[q] *
                (host[0][q] * host[0][q] + host[1][q] * host[1][q] + host[2][q] * host[2][q]) * dx * dy *
                dz +
              0.5 * mu0 * (host[3][q] * host[3][q] + host[4][q] * host[4][q] + host[5][q] * host[5][q]) *
                dx * dy * dz;
  if (!std::isfinite(energy) || !std::isfinite(maxfield))
    throw std::runtime_error("OpenCL FDTD produced a non-finite field or energy");
  reference["samples"] = std::move(samples);
  reference["frequencyResponse"] = std::move(response);
  reference["fieldSlice"] = std::move(field_slice);
  reference["maxAbsFieldVPerM"] = maxfield;
  reference["energyJ"] = energy;
  reference["backend"] = "opencl";
  reference["device"] = rt.name;
  reference["deviceIndex"] = deviceIndex;
  reference["summary"]["sampleCount"] = sample_count;
  return reference;
#else
  if (action == "devices")
    return Json{{"available", false},
                {"devices", Json::array()},
                {"reason", "Windows OpenCL runtime is not available on this platform"}};
  if (backend == "opencl") throw std::runtime_error("OpenCL backend is only implemented on Windows");
  return run_cpu();
#endif
}
}  // namespace scadagent::eda
