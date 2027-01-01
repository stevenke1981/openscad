#include "gpufem.h"

#include <cmath>
#include <algorithm>
#include <cstddef>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <tuple>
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

namespace scadagent::eda::gpu {
namespace {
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
constexpr cu success = 0, deviceGpu = 4, deviceName = 0x102B, doubleFpConfig = 0x1032;
constexpr cul memReadWrite = 1, memReadOnly = 4, memCopy = 32;

const char *source = R"CLC(
#pragma OPENCL EXTENSION cl_khr_fp64 : enable
__kernel void csr_mv(__global const uint* row,__global const uint* col,
 __global const double* ar,__global const double* ai,__global const double* xr,
 __global const double* xi,__global double* yr,__global double* yi,uint n){
 uint i=get_global_id(0); if(i>=n)return; double r=0.0,im=0.0;
 for(uint k=row[i];k<row[i+1];++k){uint j=col[k];r+=ar[k]*xr[j]-ai[k]*xi[j];im+=ar[k]*xi[j]+ai[k]*xr[j];}
 yr[i]=r;yi[i]=im;
}
__kernel void dotc(__global const double* ar,__global const double* ai,
 __global const double* br,__global const double* bi,__global double* sr,__global double* si,uint n){
 if(get_global_id(0)!=0)return; double r=0.0,im=0.0;
 for(uint i=0;i<n;++i){r+=ar[i]*br[i]+ai[i]*bi[i];im+=ar[i]*bi[i]-ai[i]*br[i];} sr[0]=r;si[0]=im;
}
__kernel void initv(__global const double* br,__global const double* bi,__global double* xr,__global double* xi,
 __global double* rr,__global double* ri,__global double* hr,__global double* hi,
 __global double* pr,__global double* pi,__global double* vr,__global double* vi,uint n){
 uint i=get_global_id(0);if(i>=n)return;xr[i]=xi[i]=0;rr[i]=hr[i]=br[i];ri[i]=hi[i]=bi[i];pr[i]=pi[i]=vr[i]=vi[i]=0;
}
__kernel void pstep(__global const double* rr,__global const double* ri,__global double* pr,__global double* pi,
 __global const double* vr,__global const double* vi,double br,double bi,double wr,double wi,uint n){
 uint i=get_global_id(0);if(i>=n)return;double qr=pr[i]-wr*vr[i]+wi*vi[i],qi=pi[i]-wr*vi[i]-wi*vr[i];
 pr[i]=rr[i]+br*qr-bi*qi;pi[i]=ri[i]+br*qi+bi*qr;
}
__kernel void precond(__global const double* ar,__global const double* ai,__global const double* dr,__global const double* di,
 __global double* yr,__global double* yi,uint n){uint i=get_global_id(0);if(i>=n)return;double den=dr[i]*dr[i]+di[i]*di[i];yr[i]=(ar[i]*dr[i]+ai[i]*di[i])/den;yi[i]=(ai[i]*dr[i]-ar[i]*di[i])/den;}
__kernel void residual(__global const double* rr,__global const double* ri,__global const double* vr,__global const double* vi,
 __global double* sr,__global double* si,double ar,double ai,uint n){uint i=get_global_id(0);if(i>=n)return;sr[i]=rr[i]-ar*vr[i]+ai*vi[i];si[i]=ri[i]-ar*vi[i]-ai*vr[i];}
__kernel void xstep(__global double* xr,__global double* xi,__global const double* ar,__global const double* ai,
 __global const double* br,__global const double* bi,double pr,double pi,double qr,double qi,uint n){
 uint i=get_global_id(0);if(i>=n)return;xr[i]+=pr*ar[i]-pi*ai[i]+qr*br[i]-qi*bi[i];xi[i]+=pr*ai[i]+pi*ar[i]+qr*bi[i]+qi*br[i];}
__kernel void rstep(__global const double* sr,__global const double* si,__global const double* tr,__global const double* ti,
 __global double* rr,__global double* ri,double wr,double wi,uint n){uint i=get_global_id(0);if(i>=n)return;rr[i]=sr[i]-wr*tr[i]+wi*ti[i];ri[i]=si[i]-wr*ti[i]-wi*tr[i];}
)CLC";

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
  using WriteBuffer = ci(__cdecl *)(queue, mem, cu, std::size_t, std::size_t, const void *, cu,
                                    const event *, event *);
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
  WriteBuffer writeBuffer{};
  ReadBuffer readBuffer{};
  Finish finish{};
  ReleaseMem releaseMem{};
  ReleaseKernel releaseKernel{};
  ReleaseProgram releaseProgram{};
  ReleaseQueue releaseQueue{};
  ReleaseContext releaseContext{};
  std::vector<std::tuple<platform, device, std::string>> candidates;
  platform selectedPlatform = nullptr;
  device selectedDevice = nullptr;
  context ctx = nullptr;
  queue q = nullptr;
  program prog = nullptr;
  kernel mv = nullptr;
  std::vector<kernel> extraKernels;
  std::vector<mem> buffers;
  std::string name;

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
    symbol(writeBuffer, "clEnqueueWriteBuffer");
    symbol(readBuffer, "clEnqueueReadBuffer");
    symbol(finish, "clFinish");
    symbol(releaseMem, "clReleaseMemObject");
    symbol(releaseKernel, "clReleaseKernel");
    symbol(releaseProgram, "clReleaseProgram");
    symbol(releaseQueue, "clReleaseCommandQueue");
    symbol(releaseContext, "clReleaseContext");
    cu platformCount = 0;
    if (std::cmp_not_equal(getPlatforms(0, nullptr, &platformCount), success) || platformCount == 0)
      return;
    std::vector<platform> platforms(platformCount);
    if (std::cmp_not_equal(getPlatforms(platformCount, platforms.data(), nullptr), success)) return;
    for (auto p : platforms) {
      cu count = 0;
      if (std::cmp_not_equal(getDevices(p, deviceGpu, 0, nullptr, &count), success) || count == 0)
        continue;
      std::vector<device> found(count);
      if (std::cmp_not_equal(getDevices(p, deviceGpu, count, found.data(), nullptr), success)) continue;
      for (auto d : found) {
        cul fp64 = 0;
        if (std::cmp_not_equal(getInfo(d, doubleFpConfig, sizeof(fp64), &fp64, nullptr), success) ||
            fp64 == 0)
          continue;
        std::size_t size = 0;
        getInfo(d, deviceName, 0, nullptr, &size);
        std::string n(size ? size : 1, '\0');
        if (size) getInfo(d, deviceName, size, n.data(), nullptr);
        while (!n.empty() && n.back() == '\0') n.pop_back();
        candidates.emplace_back(p, d, std::move(n));
      }
    }
  }
  ~Runtime()
  {
    for (auto buffer : buffers)
      if (buffer) releaseMem(buffer);
    if (mv) releaseKernel(mv);
    for (auto k : extraKernels)
      if (k) releaseKernel(k);
    if (prog) releaseProgram(prog);
    if (q) releaseQueue(q);
    if (ctx) releaseContext(ctx);
    if (lib) FreeLibrary(lib);
  }
  void check(ci e, const char *where)
  {
    if (std::cmp_not_equal(e, success))
      throw std::runtime_error(std::string(where) + " failed with OpenCL error " + std::to_string(e));
  }
  mem buffer(cul flags, std::size_t bytes, void *data)
  {
    ci e = 0;
    auto b = createBuffer(ctx, flags, bytes, data, &e);
    check(e, "clCreateBuffer");
    buffers.push_back(b);
    return b;
  }
  void arg(cu index, std::size_t size, const void *value)
  {
    check(setArg(mv, index, size, value), "clSetKernelArg");
  }
  template <typename T>
  void arg(cu index, const T& value)
  {
    arg(index, sizeof(T), static_cast<const void *>(&value));
  }
  void arg(kernel k, cu index, std::size_t size, const void *value)
  {
    check(setArg(k, index, size, value), "clSetKernelArg");
  }
  template <typename T>
  void arg(kernel k, cu index, const T& value)
  {
    arg(k, index, sizeof(T), static_cast<const void *>(&value));
  }
  void run(kernel k, std::size_t n)
  {
    check(enqueue(q, k, 1, nullptr, &n, nullptr, 0, nullptr, nullptr), "clEnqueueNDRangeKernel");
  }
};

}  // namespace

std::vector<std::string> openclDevices()
{
  Runtime const rt;
  std::vector<std::string> names;
  names.reserve(rt.candidates.size());
  for (const auto& item : rt.candidates) names.push_back(std::get<2>(item));
  return names;
}

struct OpenClCsr::Impl {
  Runtime runtime;
  mem row{}, col{}, ar{}, ai{}, xr{}, xi{}, yr{}, yi{};
  mem br{}, bi{}, dr{}, di{}, rr{}, ri{}, hr{}, hi{}, pr{}, pi{}, vr{}, vi{}, phr{}, phi{}, sr{}, si{},
    shr{}, shi{}, tr{}, ti{}, scalarR{}, scalarI{};
  kernel dotKernel{}, initKernel{}, pKernel{}, preKernel{}, residualKernel{}, xKernel{}, rKernel{};
  std::size_t size = 0;
  Impl(const std::vector<unsigned>& rows, const std::vector<unsigned>& cols,
       const std::vector<double>& real, const std::vector<double>& imag, std::size_t index)
  {
    if (index >= runtime.candidates.size())
      throw std::invalid_argument("OpenCL deviceIndex is out of range");
    runtime.selectedPlatform = std::get<0>(runtime.candidates[index]);
    runtime.selectedDevice = std::get<1>(runtime.candidates[index]);
    runtime.name = std::get<2>(runtime.candidates[index]);
    size = rows.size() - 1;
    ci error = 0;
    runtime.ctx = runtime.createContext(nullptr, 1, &runtime.selectedDevice, nullptr, nullptr, &error);
    runtime.check(error, "clCreateContext");
    runtime.q = runtime.createQueue(runtime.ctx, runtime.selectedDevice, 0, &error);
    runtime.check(error, "clCreateCommandQueue");
    const char *text = source;
    const std::size_t textSize = std::char_traits<char>::length(text);
    runtime.prog = runtime.createProgram(runtime.ctx, 1, &text, &textSize, &error);
    runtime.check(error, "clCreateProgramWithSource");
    error = runtime.buildProgram(runtime.prog, 1, &runtime.selectedDevice, "", nullptr, nullptr);
    if (std::cmp_not_equal(error, success)) {
      std::size_t logSize = 0;
      runtime.programInfo(runtime.prog, runtime.selectedDevice, 0x1183, 0, nullptr, &logSize);
      std::string log(logSize ? logSize : 1, '\0');
      if (logSize)
        runtime.programInfo(runtime.prog, runtime.selectedDevice, 0x1183, logSize, log.data(), nullptr);
      throw std::runtime_error("OpenCL sparse FEM kernel build failed: " + log);
    }
    runtime.mv = runtime.createKernel(runtime.prog, "csr_mv", &error);
    runtime.check(error, "clCreateKernel");
    const auto makeKernel = [&](const char *name) {
      auto k = runtime.createKernel(runtime.prog, name, &error);
      runtime.check(error, "clCreateKernel");
      runtime.extraKernels.push_back(k);
      return k;
    };
    dotKernel = makeKernel("dotc");
    initKernel = makeKernel("initv");
    pKernel = makeKernel("pstep");
    preKernel = makeKernel("precond");
    residualKernel = makeKernel("residual");
    xKernel = makeKernel("xstep");
    rKernel = makeKernel("rstep");
    row = runtime.buffer(memReadOnly | memCopy, rows.size() * sizeof(unsigned),
                         const_cast<unsigned *>(rows.data()));
    col = runtime.buffer(memReadOnly | memCopy, cols.size() * sizeof(unsigned),
                         const_cast<unsigned *>(cols.data()));
    ar = runtime.buffer(memReadOnly | memCopy, real.size() * sizeof(double),
                        const_cast<double *>(real.data()));
    ai = runtime.buffer(memReadOnly | memCopy, imag.size() * sizeof(double),
                        const_cast<double *>(imag.data()));
    xr = runtime.buffer(memReadWrite, size * sizeof(double), nullptr);
    xi = runtime.buffer(memReadWrite, size * sizeof(double), nullptr);
    yr = runtime.buffer(memReadWrite, size * sizeof(double), nullptr);
    yi = runtime.buffer(memReadWrite, size * sizeof(double), nullptr);
    const auto vec = [&] { return runtime.buffer(memReadWrite, size * sizeof(double), nullptr); };
    br = vec();
    bi = vec();
    dr = vec();
    di = vec();
    rr = vec();
    ri = vec();
    hr = vec();
    hi = vec();
    pr = vec();
    pi = vec();
    vr = vec();
    vi = vec();
    phr = vec();
    phi = vec();
    sr = vec();
    si = vec();
    shr = vec();
    shi = vec();
    tr = vec();
    ti = vec();
    scalarR = vec();
    scalarI = vec();
  }
  void launchMv(mem inR, mem inI, mem outR, mem outI)
  {
    const cu count = static_cast<cu>(size);
    runtime.arg(0, sizeof(row), static_cast<const void *>(&row));
    runtime.arg(1, sizeof(col), static_cast<const void *>(&col));
    runtime.arg(2, sizeof(ar), static_cast<const void *>(&ar));
    runtime.arg(3, sizeof(ai), static_cast<const void *>(&ai));
    runtime.arg(4, sizeof(inR), static_cast<const void *>(&inR));
    runtime.arg(5, sizeof(inI), static_cast<const void *>(&inI));
    runtime.arg(6, sizeof(outR), static_cast<const void *>(&outR));
    runtime.arg(7, sizeof(outI), static_cast<const void *>(&outI));
    runtime.arg(8, count);
    runtime.run(runtime.mv, size);
  }
  std::complex<double> dot(mem aR, mem aI, mem bR, mem bI)
  {
    runtime.arg(dotKernel, 0, aR);
    runtime.arg(dotKernel, 1, aI);
    runtime.arg(dotKernel, 2, bR);
    runtime.arg(dotKernel, 3, bI);
    runtime.arg(dotKernel, 4, scalarR);
    runtime.arg(dotKernel, 5, scalarI);
    runtime.arg(dotKernel, 6, static_cast<cu>(size));
    runtime.run(dotKernel, 1);
    double re = 0, im = 0;
    runtime.check(runtime.readBuffer(runtime.q, scalarR, 1, 0, sizeof(double), &re, 0, nullptr, nullptr),
                  "clEnqueueReadBuffer");
    runtime.check(runtime.readBuffer(runtime.q, scalarI, 1, 0, sizeof(double), &im, 0, nullptr, nullptr),
                  "clEnqueueReadBuffer");
    return {re, im};
  }
  OpenClSolveResult solve(const std::vector<std::complex<double>>& rhs,
                          const std::vector<std::complex<double>>& diagonal, double tolerance,
                          std::size_t maxIterations)
  {
    if (rhs.size() != size || diagonal.size() != size)
      throw std::invalid_argument("OpenCL solve vector size mismatch");
    std::vector<double> rrhs(size), irhs(size), rd(size), id(size), zero(size, 0.0);
    double bnorm2 = 0;
    for (std::size_t i = 0; i < size; ++i) {
      rrhs[i] = rhs[i].real();
      irhs[i] = rhs[i].imag();
      rd[i] = diagonal[i].real();
      id[i] = diagonal[i].imag();
      bnorm2 += std::norm(rhs[i]);
      if (std::norm(diagonal[i]) < 1e-60) throw std::invalid_argument("OpenCL Jacobi diagonal is zero");
    }
    const auto upload = [&](mem b, const std::vector<double>& v) {
      runtime.check(
        runtime.writeBuffer(runtime.q, b, 1, 0, size * sizeof(double), v.data(), 0, nullptr, nullptr),
        "clEnqueueWriteBuffer");
    };
    upload(br, rrhs);
    upload(bi, irhs);
    upload(dr, rd);
    upload(di, id);
    const cu n = static_cast<cu>(size);
    runtime.arg(initKernel, 0, br);
    runtime.arg(initKernel, 1, bi);
    runtime.arg(initKernel, 2, xr);
    runtime.arg(initKernel, 3, xi);
    runtime.arg(initKernel, 4, rr);
    runtime.arg(initKernel, 5, ri);
    runtime.arg(initKernel, 6, hr);
    runtime.arg(initKernel, 7, hi);
    runtime.arg(initKernel, 8, pr);
    runtime.arg(initKernel, 9, pi);
    runtime.arg(initKernel, 10, vr);
    runtime.arg(initKernel, 11, vi);
    runtime.arg(initKernel, 12, n);
    runtime.run(initKernel, size);
    std::complex<double> rhoOld = 1, alpha = 1, omega = 1;
    double residual = 1;
    std::size_t iterations = 0;
    if (bnorm2 == 0) residual = 0;
    for (std::size_t it = 1; it <= maxIterations && residual > tolerance; ++it) {
      const auto rho = dot(hr, hi, rr, ri);
      if (std::abs(rho) < 1e-30) break;
      const auto beta = (rho / rhoOld) * (alpha / omega);
      runtime.arg(pKernel, 0, rr);
      runtime.arg(pKernel, 1, ri);
      runtime.arg(pKernel, 2, pr);
      runtime.arg(pKernel, 3, pi);
      runtime.arg(pKernel, 4, vr);
      runtime.arg(pKernel, 5, vi);
      runtime.arg(pKernel, 6, beta.real());
      runtime.arg(pKernel, 7, beta.imag());
      runtime.arg(pKernel, 8, omega.real());
      runtime.arg(pKernel, 9, omega.imag());
      runtime.arg(pKernel, 10, n);
      runtime.run(pKernel, size);
      runtime.arg(preKernel, 0, pr);
      runtime.arg(preKernel, 1, pi);
      runtime.arg(preKernel, 2, dr);
      runtime.arg(preKernel, 3, di);
      runtime.arg(preKernel, 4, phr);
      runtime.arg(preKernel, 5, phi);
      runtime.arg(preKernel, 6, n);
      runtime.run(preKernel, size);
      launchMv(phr, phi, vr, vi);
      const auto den = dot(hr, hi, vr, vi);
      if (std::abs(den) < 1e-30) break;
      alpha = rho / den;
      runtime.arg(residualKernel, 0, rr);
      runtime.arg(residualKernel, 1, ri);
      runtime.arg(residualKernel, 2, vr);
      runtime.arg(residualKernel, 3, vi);
      runtime.arg(residualKernel, 4, sr);
      runtime.arg(residualKernel, 5, si);
      runtime.arg(residualKernel, 6, alpha.real());
      runtime.arg(residualKernel, 7, alpha.imag());
      runtime.arg(residualKernel, 8, n);
      runtime.run(residualKernel, size);
      const double snorm =
        std::sqrt(std::max(0.0, dot(sr, si, sr, si).real()) / std::max(bnorm2, 1e-30));
      if (snorm <= tolerance) {
        runtime.arg(xKernel, 0, xr);
        runtime.arg(xKernel, 1, xi);
        runtime.arg(xKernel, 2, phr);
        runtime.arg(xKernel, 3, phi);
        runtime.arg(xKernel, 4, phr);
        runtime.arg(xKernel, 5, phi);
        runtime.arg(xKernel, 6, alpha.real());
        runtime.arg(xKernel, 7, alpha.imag());
        runtime.arg(xKernel, 8, 0.0);
        runtime.arg(xKernel, 9, 0.0);
        runtime.arg(xKernel, 10, n);
        runtime.run(xKernel, size);
        iterations = it;
        break;
      }
      runtime.arg(preKernel, 0, sr);
      runtime.arg(preKernel, 1, si);
      runtime.arg(preKernel, 2, dr);
      runtime.arg(preKernel, 3, di);
      runtime.arg(preKernel, 4, shr);
      runtime.arg(preKernel, 5, shi);
      runtime.arg(preKernel, 6, n);
      runtime.run(preKernel, size);
      launchMv(shr, shi, tr, ti);
      const auto tt = dot(tr, ti, tr, ti);
      if (std::abs(tt) < 1e-30) break;
      omega = dot(tr, ti, sr, si) / tt;
      if (std::abs(omega) < 1e-30) break;
      runtime.arg(xKernel, 0, xr);
      runtime.arg(xKernel, 1, xi);
      runtime.arg(xKernel, 2, phr);
      runtime.arg(xKernel, 3, phi);
      runtime.arg(xKernel, 4, shr);
      runtime.arg(xKernel, 5, shi);
      runtime.arg(xKernel, 6, alpha.real());
      runtime.arg(xKernel, 7, alpha.imag());
      runtime.arg(xKernel, 8, omega.real());
      runtime.arg(xKernel, 9, omega.imag());
      runtime.arg(xKernel, 10, n);
      runtime.run(xKernel, size);
      runtime.arg(rKernel, 0, sr);
      runtime.arg(rKernel, 1, si);
      runtime.arg(rKernel, 2, tr);
      runtime.arg(rKernel, 3, ti);
      runtime.arg(rKernel, 4, rr);
      runtime.arg(rKernel, 5, ri);
      runtime.arg(rKernel, 6, omega.real());
      runtime.arg(rKernel, 7, omega.imag());
      runtime.arg(rKernel, 8, n);
      runtime.run(rKernel, size);
      residual = std::sqrt(std::max(0.0, dot(rr, ri, rr, ri).real()) / std::max(bnorm2, 1e-30));
      iterations = it;
      rhoOld = rho;
    }
    if (residual > tolerance) {
      launchMv(xr, xi, vr, vi);
      runtime.arg(residualKernel, 0, br);
      runtime.arg(residualKernel, 1, bi);
      runtime.arg(residualKernel, 2, vr);
      runtime.arg(residualKernel, 3, vi);
      runtime.arg(residualKernel, 4, sr);
      runtime.arg(residualKernel, 5, si);
      runtime.arg(residualKernel, 6, 1.0);
      runtime.arg(residualKernel, 7, 0.0);
      runtime.arg(residualKernel, 8, n);
      runtime.run(residualKernel, size);
      residual = std::sqrt(std::max(0.0, dot(sr, si, sr, si).real()) / std::max(bnorm2, 1e-30));
    }
    if (!std::isfinite(residual) || residual > tolerance * 1.01)
      throw std::invalid_argument("OpenCL sparse FEM failed to converge; residual=" +
                                  std::to_string(residual));
    std::vector<double> outR(size), outI(size);
    runtime.check(
      runtime.readBuffer(runtime.q, xr, 1, 0, size * sizeof(double), outR.data(), 0, nullptr, nullptr),
      "clEnqueueReadBuffer");
    runtime.check(
      runtime.readBuffer(runtime.q, xi, 1, 0, size * sizeof(double), outI.data(), 0, nullptr, nullptr),
      "clEnqueueReadBuffer");
    OpenClSolveResult out;
    out.iterations = iterations;
    out.residual = residual;
    out.x.resize(size);
    for (std::size_t i = 0; i < size; ++i) out.x[i] = {outR[i], outI[i]};
    return out;
  }
  std::vector<std::complex<double>> multiply(const std::vector<std::complex<double>>& x)
  {
    if (x.size() != size) throw std::invalid_argument("OpenCL CSR vector size mismatch");
    std::vector<double> real(size), imag(size), outReal(size), outImag(size);
    for (std::size_t i = 0; i < size; ++i) {
      real[i] = x[i].real();
      imag[i] = x[i].imag();
    }
    runtime.check(
      runtime.writeBuffer(runtime.q, xr, 1, 0, size * sizeof(double), real.data(), 0, nullptr, nullptr),
      "clEnqueueWriteBuffer");
    runtime.check(
      runtime.writeBuffer(runtime.q, xi, 1, 0, size * sizeof(double), imag.data(), 0, nullptr, nullptr),
      "clEnqueueWriteBuffer");
    const cu count = static_cast<cu>(size);
    runtime.arg(0, sizeof(row), static_cast<const void *>(&row));
    runtime.arg(1, sizeof(col), static_cast<const void *>(&col));
    runtime.arg(2, sizeof(ar), static_cast<const void *>(&ar));
    runtime.arg(3, sizeof(ai), static_cast<const void *>(&ai));
    runtime.arg(4, sizeof(xr), static_cast<const void *>(&xr));
    runtime.arg(5, sizeof(xi), static_cast<const void *>(&xi));
    runtime.arg(6, sizeof(yr), static_cast<const void *>(&yr));
    runtime.arg(7, sizeof(yi), static_cast<const void *>(&yi));
    runtime.arg(8, count);
    runtime.check(
      runtime.enqueue(runtime.q, runtime.mv, 1, nullptr, &size, nullptr, 0, nullptr, nullptr),
      "clEnqueueNDRangeKernel");
    runtime.check(runtime.readBuffer(runtime.q, yr, 1, 0, size * sizeof(double), outReal.data(), 0,
                                     nullptr, nullptr),
                  "clEnqueueReadBuffer");
    runtime.check(runtime.readBuffer(runtime.q, yi, 1, 0, size * sizeof(double), outImag.data(), 0,
                                     nullptr, nullptr),
                  "clEnqueueReadBuffer");
    std::vector<std::complex<double>> result(size);
    for (std::size_t i = 0; i < size; ++i) result[i] = {outReal[i], outImag[i]};
    return result;
  }
};

OpenClCsr::OpenClCsr(const std::vector<unsigned>& rows, const std::vector<unsigned>& cols,
                     const std::vector<double>& real, const std::vector<double>& imag,
                     std::size_t deviceIndex)
  : impl_(std::make_unique<Impl>(rows, cols, real, imag, deviceIndex))
{
}
OpenClCsr::~OpenClCsr() = default;
OpenClCsr::OpenClCsr(OpenClCsr&&) noexcept = default;
OpenClCsr& OpenClCsr::operator=(OpenClCsr&&) noexcept = default;
std::vector<std::complex<double>> OpenClCsr::multiply(const std::vector<std::complex<double>>& x)
{
  return impl_->multiply(x);
}
OpenClSolveResult OpenClCsr::solve(const std::vector<std::complex<double>>& rhs,
                                   const std::vector<std::complex<double>>& diagonal, double tolerance,
                                   std::size_t maxIterations)
{
  return impl_->solve(rhs, diagonal, tolerance, maxIterations);
}
const std::string& OpenClCsr::deviceName() const
{
  return impl_->runtime.name;
}

}  // namespace scadagent::eda::gpu
#else
namespace scadagent::eda::gpu {
struct OpenClCsr::Impl {};
std::vector<std::string> openclDevices()
{
  return {};
}
OpenClCsr::OpenClCsr(const std::vector<unsigned>&, const std::vector<unsigned>&,
                     const std::vector<double>&, const std::vector<double>&, std::size_t)
{
  throw std::runtime_error("OpenCL backend is only implemented on Windows");
}
OpenClCsr::~OpenClCsr() = default;
OpenClCsr::OpenClCsr(OpenClCsr&&) noexcept = default;
OpenClCsr& OpenClCsr::operator=(OpenClCsr&&) noexcept = default;
std::vector<std::complex<double>> OpenClCsr::multiply(const std::vector<std::complex<double>>&)
{
  throw std::runtime_error("OpenCL backend is only implemented on Windows");
}
OpenClSolveResult OpenClCsr::solve(const std::vector<std::complex<double>>&,
                                   const std::vector<std::complex<double>>&, double, std::size_t)
{
  throw std::runtime_error("OpenCL backend is only implemented on Windows");
}
const std::string& OpenClCsr::deviceName() const
{
  static const std::string empty;
  return empty;
}
}  // namespace scadagent::eda::gpu
#endif
