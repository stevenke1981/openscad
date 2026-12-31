#pragma once

#include <complex>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace scadagent::eda::gpu {

std::vector<std::string> openclDevices();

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
  const std::string& deviceName() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace scadagent::eda::gpu
