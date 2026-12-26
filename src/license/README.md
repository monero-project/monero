# Monero license library

Link the CMake target `monero_license` and include `license/monero_license.h`.
The catalog covers Monero and its dependencies, including optional components.
It is the same across builds, so an entry does not imply that a particular
component was linked.

## Reading the catalog

`monero_license_num()` returns the number of entries. If the catalog is
malformed, it returns zero and no entries are available. `monero_license_get(i)`
uses a zero-based index and returns a zeroed struct for an out-of-range index.

Each field is a borrowed byte range that remains valid while the library is
loaded. Use the supplied lengths because the fields need not be NUL-terminated.
Display the copyright line as well as the text, which can include additional
copyright notices.

```c
#include "license/monero_license.h"
#include <stdio.h>

void print_licenses(void)
{
    const size_t count = monero_license_num();
    for (size_t i = 0; i < count; ++i)
    {
        const monero_license_entry_t entry = monero_license_get(i);
        fwrite(entry.source_location, 1, entry.source_location_len, stdout);
        fputs("\nCopyright (c) ", stdout);
        fwrite(entry.year, 1, entry.year_len, stdout);
        fputc(' ', stdout);
        fwrite(entry.holder, 1, entry.holder_len, stdout);
        fputs("\n\n", stdout);
        fwrite(entry.text, 1, entry.text_len, stdout);
        fputc('\n', stdout);
    }
}
```

## Updating the catalog

Edit `sublicenses.txt.in`. Each entry starts with a line containing only
percent signs, followed by the source location, copyright line and license text.

```text
%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%
<Source location>

Copyright (c) <Year> <Holder>

<License text>
```

Use the exact prefix `Copyright (c) ` for the first copyright line. The year
field must contain no spaces. Use commas for discrete years (e.g. `2005,2007,2009`)
and `unknown` when the source gives no date. The holder may contain spaces.
Preserve any additional notices in the text. When updating a dependency, check
its license and notices against the version in the submodule, depends recipe
or Cargo.lock.

Rebuild `unit_tests` and run `unit_tests --gtest_filter='license.*' --log-level=1`
in Debug or Release. The `dump_all_short` test prints each entry's header and
the first 160 bytes of its text.
