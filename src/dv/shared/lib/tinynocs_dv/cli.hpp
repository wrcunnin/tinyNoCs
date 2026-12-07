#pragma once

#include <cassert>
#include <charconv>
#include <climits>
#include <cstdint>
#include <cstring>
#include <functional>
#include <getopt.h>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tinynocs::dv {

struct BaseConfig {
    bool trace_en = false;
    std::string trace_path = "waveform.fst";
    int trace_depth = 5;
    uint64_t cycle_limit = 100000;
    bool debug = false;
    uint32_t seed = 0;
};

class CliParser {
public:
    explicit CliParser(BaseConfig& cfg) : cfg_(cfg) {
        add_flag("trace-en", 't', "Enable FST wave tracing", cfg_.trace_en);
        add_option(
            "trace-file", 'f', "<path>", "FST output waveform path",
            [this](const char* arg) {
                cfg_.trace_path = arg;
                return true;
            });
        add_int("trace-depth", '\0', "<n>", "FST trace hierarchy depth (default: 5)",
                cfg_.trace_depth);
        add_uint64("cycle-limit", 'c', "<n>", "Set cycle count limit to n", cfg_.cycle_limit);
        add_flag("debug", 'd', "Enable debug prints", cfg_.debug);
        add_uint32("seed", 'S', "<n>", "Set RNG seed (default: 0)", cfg_.seed);
        add_option(
            "help", 'h', "", "Print this help message",
            [this](const char*) {
                help_requested_ = true;
                return false;
            },
            /*has_arg=*/false);
    }

    CliParser(const CliParser&) = delete;
    CliParser& operator=(const CliParser&) = delete;
    CliParser(CliParser&&) = delete;
    CliParser& operator=(CliParser&&) = delete;

    bool help_requested() const { return help_requested_; }

    void add_flag(std::string long_name, char short_name, std::string description, bool& target) {
        add_option(
            std::move(long_name), short_name, "", std::move(description),
            [&target](const char*) {
                target = true;
                return true;
            },
            /*has_arg=*/false);
    }

    void add_flag(
        std::string long_name,
        char short_name,
        std::string description,
        std::function<void()> on_set) {
        add_option(
            std::move(long_name), short_name, "", std::move(description),
            [cb = std::move(on_set)](const char*) {
                cb();
                return true;
            },
            /*has_arg=*/false);
    }

    void add_uint64(
        std::string long_name,
        char short_name,
        std::string arg_name,
        std::string description,
        uint64_t& target) {
        std::string opt_label = long_name;
        add_option(
            std::move(long_name), short_name, std::move(arg_name), std::move(description),
            [&target, opt_label = std::move(opt_label)](const char* arg) {
                return parse_unsigned<uint64_t>(arg, opt_label, target);
            },
            /*has_arg=*/true);
    }

    void add_uint32(
        std::string long_name,
        char short_name,
        std::string arg_name,
        std::string description,
        uint32_t& target) {
        std::string opt_label = long_name;
        add_option(
            std::move(long_name), short_name, std::move(arg_name), std::move(description),
            [&target, opt_label = std::move(opt_label)](const char* arg) {
                return parse_unsigned<uint32_t>(arg, opt_label, target);
            },
            /*has_arg=*/true);
    }

    void add_int(
        std::string long_name,
        char short_name,
        std::string arg_name,
        std::string description,
        int& target) {
        std::string opt_label = long_name;
        add_option(
            std::move(long_name), short_name, std::move(arg_name), std::move(description),
            [&target, opt_label = std::move(opt_label)](const char* arg) {
                return parse_signed<int>(arg, opt_label, target);
            },
            /*has_arg=*/true);
    }

    void add_option(
        std::string long_name,
        char short_name,
        std::string arg_name,
        std::string description,
        std::function<bool(const char*)> handler,
        bool has_arg = true) {
        for (const auto& existing : options_) {
            if (existing.long_name == long_name) {
                std::cerr << "Error: Duplicate CLI long option --" << long_name << std::endl;
                assert(false && "Duplicate CLI long option");
            }
            if (short_name != '\0' && existing.short_name == short_name) {
                std::cerr << "Error: Duplicate CLI short option -" << short_name << std::endl;
                assert(false && "Duplicate CLI short option");
            }
        }
        options_.push_back(OptionSpec{
            .long_name = std::move(long_name),
            .short_name = short_name,
            .has_arg = has_arg,
            .arg_name = std::move(arg_name),
            .description = std::move(description),
            .handler = std::move(handler),
        });
    }

    bool parse(int argc, char** argv) {
        prog_name_ = (argc > 0 && argv[0] != nullptr) ? argv[0] : "./sim";
        help_requested_ = false;

        std::vector<struct option> long_opts;
        long_opts.reserve(options_.size() + 1);
        std::string short_opts;

        for (std::size_t i = 0; i < options_.size(); ++i) {
            const auto& opt = options_[i];
            int val = (opt.short_name != '\0') ? static_cast<int>(opt.short_name)
                                               : static_cast<int>(256 + i);
            long_opts.push_back(::option{
                opt.long_name.c_str(),
                opt.has_arg ? required_argument : no_argument,
                nullptr,
                val,
            });
            if (opt.short_name != '\0') {
                short_opts.push_back(opt.short_name);
                if (opt.has_arg) {
                    short_opts.push_back(':');
                }
            }
        }
        long_opts.push_back({nullptr, 0, nullptr, 0});

        optind = 1;
        for (;;) {
            int option_index = 0;
            int c = getopt_long(argc, argv, short_opts.c_str(), long_opts.data(), &option_index);
            if (c == -1) {
                break;
            }
            if (c == '?') {
                print_help();
                return false;
            }

            const OptionSpec* matched = nullptr;
            for (std::size_t i = 0; i < options_.size(); ++i) {
                int expected = (options_[i].short_name != '\0')
                                   ? static_cast<int>(options_[i].short_name)
                                   : static_cast<int>(256 + i);
                if (c == expected) {
                    matched = &options_[i];
                    break;
                }
            }

            if (matched == nullptr) {
                print_help();
                return false;
            }

            if (!matched->handler(matched->has_arg ? optarg : nullptr)) {
                if (help_requested_) {
                    print_help();
                }
                return false;
            }
        }

        if (optind < argc) {
            std::cerr << "Error: Unexpected positional argument '" << argv[optind] << "'"
                      << std::endl;
            print_help();
            return false;
        }

        return true;
    }

    void print_help() const {
        std::cerr << "Usage: " << prog_name_ << " [flags...]" << std::endl;
        for (const auto& opt : options_) {
            std::cerr << "\t--" << opt.long_name;
            if (opt.has_arg && !opt.arg_name.empty()) {
                std::cerr << " " << opt.arg_name;
            }
            if (opt.short_name != '\0') {
                std::cerr << " (-" << opt.short_name << ")";
            }
            std::cerr << ": " << opt.description << std::endl;
        }
    }

private:
    struct OptionSpec {
        std::string long_name;
        char short_name;
        bool has_arg;
        std::string arg_name;
        std::string description;
        std::function<bool(const char*)> handler;
    };

    static int detect_base(std::string_view& sv) {
        if (sv.size() >= 2 && sv[0] == '0' && (sv[1] == 'x' || sv[1] == 'X')) {
            sv.remove_prefix(2);
            return 16;
        }
        if (sv.size() >= 2 && sv[0] == '0' && (sv[1] == 'b' || sv[1] == 'B')) {
            sv.remove_prefix(2);
            return 2;
        }
        return 10;
    }

    template <typename UInt>
    static bool parse_unsigned(const char* arg, const std::string& label, UInt& out) {
        if (arg == nullptr || *arg == '\0') {
            std::cerr << "Error: Empty unsigned value for --" << label << std::endl;
            return false;
        }
        std::string_view sv(arg);
        int base = detect_base(sv);
        if (sv.empty()) {
            std::cerr << "Error: Invalid unsigned value '" << arg << "' for --" << label
                      << std::endl;
            return false;
        }
        UInt val = 0;
        auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val, base);
        if (ec == std::errc::result_out_of_range) {
            std::cerr << "Error: Input value '" << arg << "' for --" << label
                      << " is out of range (max " << std::numeric_limits<UInt>::max() << ")"
                      << std::endl;
            return false;
        }
        if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
            std::cerr << "Error: Invalid unsigned value '" << arg << "' for --" << label
                      << std::endl;
            return false;
        }
        out = val;
        return true;
    }

    template <typename SInt>
    static bool parse_signed(const char* arg, const std::string& label, SInt& out) {
        if (arg == nullptr || *arg == '\0') {
            std::cerr << "Error: Empty integer value for --" << label << std::endl;
            return false;
        }
        std::string_view sv(arg);
        bool neg = false;
        if (sv.front() == '-') {
            neg = true;
            sv.remove_prefix(1);
        }
        int base = detect_base(sv);
        if (sv.empty()) {
            std::cerr << "Error: Invalid integer value '" << arg << "' for --" << label
                      << std::endl;
            return false;
        }
        // Parse magnitude into uint64_t so negative hex/binary and INT_MIN work cleanly
        uint64_t mag = 0;
        auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), mag, base);
        if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
            std::cerr << "Error: Invalid integer value '" << arg << "' for --" << label
                      << std::endl;
            return false;
        }
        const uint64_t max_pos = static_cast<uint64_t>(std::numeric_limits<SInt>::max());
        const uint64_t max_neg = max_pos + 1ULL;
        if ((!neg && mag > max_pos) || (neg && mag > max_neg)) {
            std::cerr << "Error: Input value '" << arg << "' for --" << label
                      << " is out of range" << std::endl;
            return false;
        }
        out = neg ? static_cast<SInt>(-static_cast<int64_t>(mag - 1ULL) - 1LL)
                  : static_cast<SInt>(mag);
        return true;
    }

    BaseConfig& cfg_;
    std::vector<OptionSpec> options_;
    std::string prog_name_ = "./sim";
    bool help_requested_ = false;
};

} // namespace tinynocs::dv
