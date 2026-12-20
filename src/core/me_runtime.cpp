#include "me_runtime.h"
#include "me_post.h"
#include "props.h"

#include <chrono>
#include <cmath>
#include <cstring>

namespace amr {
bool read_me_post(Linker& linker, const std::string& level, MePost& out, std::string& error) {
    auto fail = [&](const char* field) {
        error = level + ": invalid WorldInfo." + field;
        return false;
    };
    for (size_t i = 0; i < linker.packages().size(); ++i) {
        const auto& pkg = *linker.packages()[i];
        if (pkg.name() != level || !pkg.summary().is_me()) continue;
        for (const auto* obj : linker.package_exports(i)) {
            if (!obj || !obj->props || !obj->cls || obj->cls->name != names().make("WorldInfo"))
                continue;
            const auto* settings = obj->cls->find_prop(names().make("DefaultPostProcessSettings"));
            auto* type = settings && settings->pk == PropKind::Struct ? prop_struct_type(settings) : nullptr;
            if (!type) return fail("DefaultPostProcessSettings");
            const auto* data = obj->props + settings->offset;
            MePost post;
            auto scalar = [&](const char* name, float& value) {
                const auto* p = type->find_prop(names().make(name));
                if (!p || p->pk != PropKind::Float || p->elem_size != 4) return false;
                std::memcpy(&value, data + p->offset, sizeof value);
                return std::isfinite(value) && value > 0;
            };
            if (!scalar("Scene_ExposureLow", post.low) || !scalar("Scene_ExposureHigh", post.high) ||
                post.low > post.high) return fail("Scene_ExposureLow/High");
            const auto* curves = type->find_prop(names().make("Curves"));
            auto* curve = curves && curves->pk == PropKind::Struct ? prop_struct_type(curves) : nullptr;
            if (!curve) return fail("Curves");
            auto coefficients = [&](const char* name, auto& dst) {
                const auto* p = curve->find_prop(names().make(name));
                if (!p || p->pk != PropKind::Struct || p->array_dim != MePost::segments + 1 ||
                    p->elem_size != sizeof dst[0]) return false;
                std::memcpy(dst, data + curves->offset + p->offset, sizeof dst);
                for (const auto& row : dst)
                    for (float c : row) if (!std::isfinite(c)) return false;
                return true;
            };
            if (!coefficients("Ms", post.slope)) return fail("Curves.Ms");
            if (!coefficients("Bs", post.intercept)) return fail("Curves.Bs");
            out = post;
            return true;
        }
    }
    return fail("missing");
}


bool MeRuntime::boot(const std::string& root, const std::string& language, const Log& log, Use use) {
    using std::to_string;
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    const auto io_start = io_counters();
    auto fail = [&](const std::string& reason) {
        log("ERROR " + reason);
        return false;
    };
    if (!linker.packages().empty()) return fail("runtime already started");
    std::string error;
    if (!load_pc_config(root + "/game", language, &config, &error)) return fail(error);
    log("config sources=" + to_string(config.sources) + " files=" + to_string(config.files.size()) +
        " sections=" + to_string(config.sections) + " keys=" + to_string(config.keys));

    const auto open_begin = Clock::now();
    // The persistent package and its sublevels have cross-imports and four
    // additional script structs. Link the whole closure before building CDOs.
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame",
                             "Tutorial_p", "Tutorial_Art", "Tutorial_LW", "Tutorial_Spt",
                             "Tutorial_lgts", "Tutorial_Bac", "Tutorial_Aud"}) {
        auto pkg = Package::load_file(root + "/plain/" + name + ".upk", Package::Mode::kStream, &error);
        if (!pkg) return fail(std::string(name) + ": " + error);
        if (!pkg->summary().is_me()) return fail(std::string(name) + ": expected v536/43 LE");
        linker.add_package(std::move(pkg));
    }
    log("stream tables=" + to_string(linker.packages().size()));
    const auto link_begin = Clock::now();
    const bool linked = linker.link();
    const auto linked_at = Clock::now();
    const auto& s = linker.stats();
    log("link exports=" + to_string(s.exports) + " imports=" + to_string(s.imports) +
        " shells=" + to_string(s.imports_synthesized) + " unresolved=" + to_string(s.imports_unresolved) +
        " scripts=" + to_string(s.scripts_ok) + "/" + to_string(s.scripts));
    if (!linker.errors().empty()) return fail(linker.errors().front());
    if (!linked || linker.profile() != GameProfile::MirrorsEdge || s.imports_unresolved ||
        s.fields_failed || s.scripts_failed || s.scripts_ok != s.scripts) return fail("link incomplete");

    const bool built = instantiate_all(linker, &instances, [&] {
        applied = apply_config(linker, config, config);
        log("CDO applied=" + to_string(applied.props_applied) + " inherited=" +
            to_string(applied.props_inherited) + " localized=" + to_string(applied.localized_applied) +
            " failed=" + to_string(applied.import_failed) + " missing=" + to_string(applied.objects_missing));
        for (const auto& item : applied.failed)
            log(item.first + " x" + to_string(item.second) + ": " +
                applied.failed_example.at(item.first).substr(0, 180));
    });
    auto us = [](auto duration) {
        return std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(duration).count());
    };
    log("SP00 open_us=" + us(link_begin - open_begin) + " link_us=" + us(linked_at - link_begin) +
        " instantiate_us=" + us(Clock::now() - linked_at));
    log("instances=" + to_string(instances.objects) + " CDOs=" + to_string(instances.cdos) +
        " tags=" + to_string(instances.tags_parsed) + " failures=" + to_string(instances.failures));
    uint64_t bytes = 0, size = 0;
    for (const auto& pkg : linker.packages()) {
        if (!pkg->io_error().empty()) return fail(pkg->io_error());
        bytes += pkg->file_bytes_read();
        size += pkg->file_size();
        if (use == Use::Runtime) pkg->release_bytes();
        else pkg->release_bodies();  // native decoders need the package file, not cached tags
    }
    const auto io = io_delta(io_start);
    log("IO reads=" + to_string(io.reads) + " disk_bytes=" + to_string(io.disk_bytes) +
        " read_us=" + to_string(io.read_us) + " package_bytes=" + to_string(bytes) + " logical=" + to_string(size) +
        " resident_graph=" + to_string(linker.memory_report().accounted()) +
        " elapsed_ms=" + to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - start).count()));
    if (!instances.errors.empty()) return fail(instances.errors.front());
    if (!built || instances.cdos != s.classes || instances.tags_failed || instances.size_mismatch ||
        instances.unknown_props || instances.bad_array_index || instances.unsupported_props ||
        instances.enum_value_missing) return fail("instance layout incomplete");

    auto* jump = linker.find_class("TdGame.TdMove_Jump");
    auto* prop = jump ? jump->find_prop(names().make("BaseJumpZ")) : nullptr;
    const auto* section = config.section("PawnMovement.ini", "TdGame.TdMove_Jump");
    const auto* key = section ? section->find("BaseJumpZ") : nullptr;
    float expected = 0, actual = 0;
    if (!prop || prop->pk != PropKind::Float || !jump->cdo || !jump->cdo->props ||
        !key || !key->read_float(&expected)) return fail("missing jump config or CDO");
    std::memcpy(&actual, jump->cdo->props + prop->offset, sizeof actual);
    log("TdMove_Jump.BaseJumpZ=" + to_string(actual) + " ini=" + to_string(expected));
    if (actual != expected) return fail("jump CDO mismatch");
    if (applied.import_failed || applied.objects_missing) return fail("config incomplete");
    vm = std::make_unique<Vm>(linker);
    vm->register_core_natives();
    log("Core bindings=" + to_string(vm->native_count()));
    return true;
}

}  // namespace amr
