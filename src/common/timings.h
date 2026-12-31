#pragma once

#include <ctime>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

class TimingsDatabase
{
public:
  struct instance
  {
    time_t t;
    size_t npoints;
    double min, max, mean, median, stddev, npskew;
    std::vector<uint64_t> deciles;
  };

public:
  explicit TimingsDatabase(const std::string &filename);
  ~TimingsDatabase();

  const instance* get_most_recent(const char *name) const;
  void add(const char *name, const instance &data);

private:
  void load();
  void save();

  std::string filename;
  std::vector<std::pair<std::string, instance>> instances;
  size_t loaded_instances = 0;
};
