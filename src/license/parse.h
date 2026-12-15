/* Copyright (c) 2026, The Monero Project
 *
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without modification, are
 * permitted provided that the following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of
 *    conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list
 *    of conditions and the following disclaimer in the documentation and/or other
 *    materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be
 *    used to endorse or promote products derived from this software without specific
 *    prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 * INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
 * STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF
 * THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#pragma once

#include "monero_license.h"

#include <string_view>

namespace monero_license
{
    // The returned views and all entries point into the embedded catalog.
    inline std::string_view take_line(std::string_view& input)
    {
        const auto line = input.substr(0, input.find_first_of("\r\n"));
        input.remove_prefix(line.size());
        while (!input.empty() && (input.front() == '\r' || input.front() == '\n'))
            input.remove_prefix(1);
        return line;
    }

    inline bool is_separator(std::string_view line)
    {
        return !line.empty() && line.find_first_not_of('%') == std::string_view::npos;
    }

    inline bool is_blank(std::string_view value)
    {
        return value.find_first_not_of(" \t\r\n") == std::string_view::npos;
    }

    // Only use the output if the entire catalog parses successfully.
    template<size_t N>
    bool parse(std::string_view input, monero_license_entry_t (&entries)[N])
    {
        constexpr std::string_view prefix = "Copyright (c) ";
        if (input.find('\0') != std::string_view::npos || !is_separator(take_line(input)))
            return false;

        for (auto& entry : entries)
        {
            const auto source = take_line(input);
            auto copyright = take_line(input);
            if (is_blank(source) || is_separator(source) || copyright.substr(0, prefix.size()) != prefix)
                return false;

            copyright.remove_prefix(prefix.size());
            const auto space = copyright.find_first_of(" \t");
            if (space == 0 || space == std::string_view::npos || copyright[space] != ' ')
                return false;
            const auto year = copyright.substr(0, space);
            const auto holder = copyright.substr(space + 1);
            if (is_blank(holder))
                return false;

            // Keep the original line endings and blank lines in the license text.
            const auto text = input;
            size_t text_len = 0;
            while (!input.empty())
            {
                if (is_separator(take_line(input)))
                {
                    if (input.empty())
                        return false;
                    break;
                }
                text_len = text.size() - input.size();
            }
            if (is_blank(text.substr(0, text_len)))
                return false;

            entry = {source.data(), source.size(), year.data(), year.size(),
                     holder.data(), holder.size(), text.data(), text_len};
        }
        return input.empty();
    }
}
