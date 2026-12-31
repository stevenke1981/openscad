#include "gpufem.h"

#include <cstddef>
#include <complex>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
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
    arg(index, sizeof(T), &value);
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
const std::string& OpenClCsr::deviceName() const
{
  static const std::string empty;
  return empty;
}
}  // namespace scadagent::eda::gpu
#endif
