#include <cstdio>
#include <cstring>

#include "core/me_runtime.h"

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        std::fprintf(stderr, "usage: me_boot <data root> [INT|FRA]\n");
        return 2;
    }
    amr::MeRuntime runtime;
    const bool ok = runtime.boot(argv[1], argc > 2 ? argv[2] : "FRA",
                                 [](const std::string& line) { std::puts(line.c_str()); });
    int n = 0;
    for (const auto& pair : runtime.applied.missing_objects) {
        if (n++ == 10) break;
        std::printf("missing %dx %s\n", pair.second, pair.first.c_str());
    }
    if (!ok) return 1;
    // Independent checks against the unmodified 41238 inputs, not runtime
    // constants: the configuration may be edited on the target.
    const auto& stats = runtime.linker.stats();
    if (stats.exports != 116490 || stats.scripts_ok != 11820 || runtime.instances.cdos != 2086 ||
        runtime.instances.tags_parsed != 475176 || runtime.config.sources !=
            (argc > 2 && amr::NameTable::lower(argv[2]) == "int" ? 89 : 140)) {
        std::fprintf(stderr, "unexpected GOG 41238 closure or config tree\n");
        return 1;
    }
    struct Expected { const char* type; const char* name; float value; };
    for (auto check : {Expected{"TdGame.TdMove_Jump", "BaseJumpZ", 630.0f},
                       Expected{"TdGame.TdMove_MeleeCrouch", "MeleeDamage", 33.5f}}) {
        auto* cls = runtime.linker.find_class(check.type);
        auto* prop = cls ? cls->find_prop(amr::names().make(check.name)) : nullptr;
        if (!prop || prop->pk != amr::PropKind::Float || !cls->cdo || !cls->cdo->props) return 1;
        float value;
        std::memcpy(&value, cls->cdo->props + prop->offset, sizeof value);
        if (value != check.value) {
            std::fprintf(stderr, "unexpected CDO %s.%s: %g\n", check.type, check.name, value);
            return 1;
        }
    }
    return 0;
}
