// Batch routing for fixed Rev C placement. All dimensions on input are mm.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <queue>
#include <vector>
#include <string>

namespace {
constexpr int W = 1401, H = 501, N = W * H;
int cost[2 * N], parent[2 * N];
unsigned char mask[2 * N], novia[N];
struct Point {
  double x, y;
};
struct Item {
  std::string net;
  int layers;
  Point a, b;
  double r;
  bool pad;
};
std::vector<Item> items;
int point(Point p)
{
  return std::lround(p.y * 10) * W + std::lround(p.x * 10);
}
Point mm(int n)
{
  return {(n % W) * .1, (n % N / W) * .1};
}
double sq(double v)
{
  return v * v;
}
void paint(const Item& s, const std::string& net, double radius)
{
  const double margin = s.r + .5 + radius;
  const int x0 = std::max(0, int((std::min(s.a.x, s.b.x) - margin) * 10));
  const int y0 = std::max(0, int((std::min(s.a.y, s.b.y) - margin) * 10));
  const int x1 = std::min(W - 1, int((std::max(s.a.x, s.b.x) + margin) * 10));
  const int y1 = std::min(H - 1, int((std::max(s.a.y, s.b.y) + margin) * 10));
  const double dx = s.b.x - s.a.x, dy = s.b.y - s.a.y;
  for (int y = y0; y <= y1; y++)
    for (int x = x0; x <= x1; x++) {
      const int n = y * W + x;
      const double px = x * .1 - s.a.x, py = y * .1 - s.a.y;
      const double f = std::clamp((px * dx + py * dy) / std::max(1e-12, dx * dx + dy * dy), 0., 1.);
      const double d = s.pad ? sq(std::max({0., -px, px - dx})) + sq(std::max({0., -py, py - dy}))
                             : sq(px - f * dx) + sq(py - f * dy);
      if (d < sq(s.r + .49) && (s.net != net || s.pad || s.layers == 3)) novia[n] = 1;
      if (s.net == net || d >= sq(s.r + .18 + radius)) continue;
      if (s.layers & 1) mask[n] = 1;
      if (s.layers & 2) mask[n + N] = 1;
    }
}
void route(const std::string& net, Point start, Point end, int la, int lb, double width)
{
  std::fill_n(mask, 2 * N, 0);
  std::fill_n(novia, N, 0);
  std::fill_n(cost, 2 * N, 100000000);
  for (auto& s : items) paint(s, net, width / 2);
  const int dst = point(end);
  auto heuristic = [&](int n) {
    int dx = std::abs(n % W - dst % W), dy = std::abs((n % N) / W - dst / W);
    return lb ? 10 * std::max(dx, dy) + 4 * std::min(dx, dy) : 0;
  };
  using Q = std::pair<int, int>;
  std::priority_queue<Q, std::vector<Q>, std::greater<Q>> q;
  for (int l = 0; l < 2; l++)
    if (la & (1 << l)) {
      const int a = point(start) + l * N;
      cost[a] = 0;
      parent[a] = -1;
      q.push({heuristic(a), a});
    }
  int goal = -1;
  while (!q.empty()) {
    auto [d, u] = q.top();
    q.pop();
    int x = u % W, y = u % N / W;
    if (d != cost[u] + heuristic(u)) continue;
    const bool goodVia = x >= 7 && x < W - 7 && y >= 7 && y < H - 7 && !novia[u % N];
    if (lb ? (u % N == dst && (lb & (1 << (u / N)))) : goodVia) {
      goal = u;
      break;
    }
    auto relax = [&](int v, int w) {
      if (mask[v] || cost[u] + w >= cost[v]) return;
      cost[v] = cost[u] + w;
      parent[v] = u;
      q.push({cost[v] + heuristic(v), v});
    };
    for (int j = -1; j <= 1; j++)
      for (int i = -1; i <= 1; i++) {
        if ((!i && !j) || x + i < 6 || x + i >= W - 6 || y + j < 6 || y + j >= H - 6) continue;
        int k = i + j * W;
        relax(u + k, (i && j ? 14 : 10) + (parent[u] >= 0 && u - parent[u] != k ? 17 : 0));
      }
    if (goodVia && lb) relax((u + N) % (2 * N), 260);
  }
  if (goal < 0) {
    std::cerr << "No route " << net << " " << start.x << "," << start.y << " -> " << end.x << ","
              << end.y << "\n";
    std::exit(2);
  }
  std::vector<int> steps;
  for (int i = goal; i != -1; i = parent[i]) steps.push_back(i);
  std::reverse(steps.begin(), steps.end());
  std::cout << net << " " << width;
  for (size_t i = 0; i < steps.size(); i++) {
    int u = steps[i];
    if (i && i + 1 < steps.size() && u - steps[i - 1] == steps[i + 1] - u) continue;
    Point a = mm(u);
    if (i) {
      int j = int(i) - 1;
      while (j > 0 && steps[j] - steps[j - 1] == u - steps[i - 1]) --j;
      Point b = mm(steps[j]);
      if (steps[j] / N != u / N) items.push_back({net, 3, a, a, .31, false});
      else items.push_back({net, 1 << (u / N), a, b, width / 2, false});
    }
    std::cout << " " << a.x << " " << a.y << " " << u / N;
  }
  if (!lb) items.push_back({net, 3, mm(goal), mm(goal), .31, false});
  std::cout << "\n";
}
}  // namespace
int main()
{
  std::string kind, net;
  while (std::cin >> kind >> net) {
    Point a, b;
    int l;
    double r;
    if (!(std::cin >> a.x >> a.y >> b.x >> b.y >> l >> r)) return 1;
    if (kind == "link") {
      int last;
      if (!(std::cin >> last)) return 1;
      route(net, a, b, l, last, r);
    } else items.push_back({net, l, a, b, r, kind == "pad"});
  }
  return std::cin.eof() ? 0 : 1;
}
