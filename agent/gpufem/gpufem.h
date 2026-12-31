#pragma once

#include <complex>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace scadagent::eda::gpu {

std::vector<std::string> openclDevices();

struct OpenClSolveResult {
  std::vector<std::complex<double>> x;
  std::size_t iterations = 0;
  double residual = 1;
};

class OpenClCsr
{
public:
  OpenClCsr(const std::vector<unsigned>& rowOffsets, const std::vector<unsigned>& columns,
            const std::vector<double>& real, const std::vector<double>& imag, std::size_t deviceIndex);
  ~OpenClCsr();
  OpenClCsr(OpenClCsr&&) noexcept;
  OpenClCsr& operator=(OpenClCsr&&) noexcept;
  OpenClCsr(const OpenClCsr&) = delete;
  OpenClCsr& operator=(const OpenClCsr&) = delete;
  std::vector<std::complex<double>> multiply(const std::vector<std::complex<double>>& x);
  OpenClSolveResult solve(const std::vector<std::complex<double>>& rhs,
                          const std::vector<std::complex<double>>& diagonal, double tolerance,
                          std::size_t maxIterations);
  const std::string& deviceName() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace scadagent::eda::gpu
