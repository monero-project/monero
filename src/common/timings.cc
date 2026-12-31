#include <string.h>
#include <errno.h>
#include <time.h>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <inttypes.h>
#include "misc_log_ex.h"
#include "timings.h"

namespace
{
  constexpr size_t n_deciles = 11;
  using timing_fields = std::array<std::string, 8 + n_deciles>;

  bool split_record(const std::string &line, bool csv, timing_fields &fields, size_t &name_end)
  {
    // Benchmark names can contain commas, so split the fixed set of fields from the end.
    size_t end = line.size() - (csv ? 1 : 0);
    for (size_t n = fields.size(); n > 0; --n)
    {
      const char separator = csv ? ',' : (n == 1 ? '\t' : ' ');
      if (end == 0)
        return false;
      const size_t pos = line.rfind(separator, end - 1);
      if (pos == std::string::npos || pos + 1 == end)
        return false;
      fields[n - 1] = line.substr(pos + 1, end - pos - 1);
      end = pos;
    }
    name_end = end;
    return true;
  }

  template <typename T>
  bool parse_integer(const std::string &field, T &value)
  {
    const char *end = field.data() + field.size();
    const auto result = std::from_chars(field.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end;
  }

  bool parse_double(const std::string &field, double &value)
  {
    char *end;
    value = std::strtod(field.c_str(), &end);
    return end != field.data() && end == field.data() + field.size();
  }

  bool parse_record(const timing_fields &fields, TimingsDatabase::instance &record)
  {
    if (!parse_integer(fields[0], record.t) || !parse_integer(fields[1], record.npoints) ||
        !parse_double(fields[2], record.min) || !parse_double(fields[3], record.max) ||
        !parse_double(fields[4], record.mean) || !parse_double(fields[5], record.median) ||
        !parse_double(fields[6], record.stddev) || !parse_double(fields[7], record.npskew))
      return false;

    record.deciles.resize(n_deciles);
    for (size_t n = 0; n < n_deciles; ++n)
    {
      if (!parse_integer(fields[8 + n], record.deciles[n]))
        return false;
    }
    return true;
  }
}

TimingsDatabase::TimingsDatabase(const std::string &filename):
  filename(filename)
{
  if (!filename.empty())
    load();
}

TimingsDatabase::~TimingsDatabase()
{
  save();
}

void TimingsDatabase::load()
{
  std::ifstream f(filename);
  if (!f)
  {
    MDEBUG("Failed to load timings file " << filename << ": " << strerror(errno));
    return;
  }
  std::string line;
  while (std::getline(f, line))
  {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty())
      continue;

    const bool csv = line.back() == ',';
    const size_t tab = line.find('\t');
    if (!csv && tab == std::string::npos)
      continue; // Skip run timestamps.

    timing_fields fields;
    size_t name_end;
    instance record;
    if (!split_record(line, csv, fields, name_end) || (!csv && name_end != tab) ||
        !parse_record(fields, record))
    {
      MDEBUG("Skipping malformed timing record in " << filename);
      continue;
    }

    instances.emplace_back(line.substr(0, name_end), std::move(record));
  }
  loaded_instances = instances.size();
}

void TimingsDatabase::save()
{
  if (filename.empty() || instances.size() == loaded_instances)
    return;

  FILE *f = fopen(filename.c_str(), "a");
  if (!f)
  {
    MERROR("Failed to write to file " << filename << ": " << strerror(errno));
    return;
  }

  const std::time_t now = std::time(nullptr);
  const std::tm *utc = std::gmtime(&now);
  char timestamp[22];
  const bool formatted = now != std::time_t(-1) && utc &&
    std::strftime(timestamp, sizeof(timestamp), "%F : %T", utc);
  fprintf(f, "\n%s\n", formatted ? timestamp : "TIME_ERROR_");

  for (auto it = instances.begin() + loaded_instances; it != instances.end(); ++it)
  {
    const auto &i = *it;
    fprintf(f, "%s,", i.first.c_str());
    fprintf(f, "%" PRIuMAX ",", static_cast<uintmax_t>(i.second.t));
    fprintf(f, "%zu,", i.second.npoints);
    fprintf(f, "%f,", i.second.min);
    fprintf(f, "%f,", i.second.max);
    fprintf(f, "%f,", i.second.mean);
    fprintf(f, "%f,", i.second.median);
    fprintf(f, "%f,", i.second.stddev);
    fprintf(f, "%f,", i.second.npskew);
    for (uint64_t v: i.second.deciles)
      fprintf(f, "%" PRIu64 ",", v);
    fputc('\n', f);
  }
  fclose(f);
}

const TimingsDatabase::instance* TimingsDatabase::get_most_recent(const char *name) const
{
  time_t latest_time = 0;
  const TimingsDatabase::instance *instance_ptr = nullptr;

  for (const auto &i: instances)
  {
    if (i.first != name)
      continue;
    // Older runs without --stats may have recorded only zeroes.
    if (i.second.npoints == 0 || i.second.mean <= 0 || !std::isfinite(i.second.mean))
      continue;
    if (i.second.t < latest_time)
      continue;

    latest_time  = i.second.t;
    instance_ptr = &i.second;
  }
  return instance_ptr;
}

void TimingsDatabase::add(const char *name, const instance &i)
{
  instances.emplace_back(name, i);
}
