#include "../plugins/manifest_contract.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

std::filesystem::path path_from_utf8(const std::string& s) {
    std::u8string u8(reinterpret_cast<const char8_t*>(s.data()), s.size());
    return std::filesystem::path(u8);
}

std::string utf8_from_path(const std::filesystem::path& p) {
    std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

void print_usage() {
    std::cout << "Usage: wde_validate_manifest [--quiet] <widget.toml | plugin-dir | plugins-root>...\n"
              << "Validates widget.toml v1 manifests with the shared Hiraeth contract.\n"
              << "Exit codes: 0 valid (warnings allowed), 1 validation failure, 2 usage error.\n";
}

void collect_targets(const std::filesystem::path& p, std::vector<std::filesystem::path>& out) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return;
    if (std::filesystem::is_regular_file(p, ec)) {
        out.push_back(p);
        return;
    }
    if (!std::filesystem::is_directory(p, ec)) return;
    std::filesystem::path direct = p / wde::kWidgetManifestFileName;
    if (std::filesystem::is_regular_file(direct, ec)) {
        out.push_back(direct);
        return;
    }
    std::vector<std::filesystem::path> children;
    for (const auto& entry : std::filesystem::directory_iterator(p, ec)) {
        if (ec) break;
        std::error_code ec2;
        if (!entry.is_directory(ec2)) continue;
        std::filesystem::path m = entry.path() / wde::kWidgetManifestFileName;
        if (std::filesystem::is_regular_file(m, ec2)) children.push_back(m);
    }
    std::sort(children.begin(), children.end());
    out.insert(out.end(), children.begin(), children.end());
}

}  // namespace

int main(int argc, char** argv) {
    bool quiet = false;
    std::vector<std::string> inputs;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--quiet" || arg == "-q") {
            quiet = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else {
            inputs.push_back(arg);
        }
    }
    if (inputs.empty()) {
        print_usage();
        return 2;
    }

    std::vector<std::filesystem::path> targets;
    for (const auto& in : inputs) {
        std::filesystem::path p = path_from_utf8(in);
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) {
            std::cerr << in << ": error: path not found\n";
            return 1;
        }
        size_t before = targets.size();
        collect_targets(p, targets);
        if (targets.size() == before) {
            std::cerr << in << ": error: no widget.toml found\n";
            return 1;
        }
    }

    int failures = 0;
    for (const auto& target : targets) {
        const std::string path_utf8 = utf8_from_path(target);
        wde::PluginManifest manifest;
        wde::ManifestValidationResult diag;
        const bool ok = wde::validate_manifest_file_utf8(path_utf8, manifest, diag);
        if (!quiet) {
            std::string text = wde::format_manifest_diagnostics(diag, path_utf8);
            if (!text.empty()) std::cout << text;
        }
        if (!ok) {
            ++failures;
            if (quiet) std::cerr << path_utf8 << ": " << wde::first_manifest_error(diag) << "\n";
            continue;
        }
        if (!quiet) {
            std::cout << "OK " << path_utf8
                      << " (id=" << manifest.id
                      << ", version=" << manifest.version
                      << ", elements=" << manifest.elements.size()
                      << ", warnings=" << diag.warning_count() << ")\n";
        }
    }
    return failures == 0 ? 0 : 1;
}
