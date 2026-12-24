// The ticks of the moves (cases_moves.py). Part of host_moves.cpp, to reach the local functions of me_parkour.cpp.
namespace {
uint32_t word(const void* at, PropKind kind) {
    uint32_t v = 0;
    std::memcpy(&v, at, kind == PropKind::Byte ? 1 : 4);
    return v;
}

// Answers the questions of a move with the rows of the case, and keeps them.
struct MoveWorld final : CollisionWorld {
    Bench& b;
    CollisionStats none{};
    explicit MoveWorld(Bench& bench) : b(bench) {}
    void keep(const std::string& key, const Vec3& v) {
        const float at[]{v.x, v.y, v.z};
        for (int k = 0; k < 3; ++k) b.number(key + "+" + std::to_string(4 * k)) = at[k];
    }
    bool ask(const std::string& kind, const Vec3& start, const Vec3& end, const Vec3& extent, uint32_t flags, SweepHit* hit) {
        const auto n = kind + std::to_string(++b.loose(kind + "s"));
        keep(n + ".start", start);
        keep(n + ".end", end);
        keep(n + ".extent", extent);
        b.loose(n + ".flags") = flags;
        if (!b.loose(n + ".hit")) return false;
        if (hit) {
            *hit = {};
            hit->time = b.number(n + ".time");
            hit->location = vector(b, n + ".location");
            hit->normal = vector(b, n + ".normal");
            for (const auto& [label, object] : b.objects) if (label == n + "_actor") hit->actor = object;
        }
        return true;
    }
    bool sweep_cylinder(const Vec3& start, const Vec3& end, float r, float h, SweepHit* hit, const Vec3*, const LineTraceQuery*) override {
        return ask("sweep", start, end, {r, r, h}, 0, hit);
    }
    bool line_trace(const Vec3& start, const Vec3& end, const Vec3& extent, SweepHit* hit, const Object*, float, bool,
                    SweepContact, const LineTraceQuery* query) override {
        const auto* policy = query ? static_cast<const ActorLineTrace*>(query->context) : nullptr;
        return ask("trace", start, end, extent, policy ? policy->flags : 0, hit);
    }
    const CollisionStats& stats() const override { return none; }
};

// Keeps the arguments of the script functions, and gives the answers of the case.
void answer(Bench& b, Object* object, const char* name, const Bench::Write& write, const Bench::Read& read) {
    auto* fn = b.world.linker().find_function(object->cls, names().make(name));
    if (!fn) throw std::runtime_error(std::string("no script function ") + name);
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    if (write) write(fn, parms.data());
    for (const Property* p : fn->own_props) {
        if (!(p->prop_flags & CPF_Parm) || p->prop_flags & CPF_ReturnParm) continue;
        const auto* at = parms.data() + p->offset;
        b.loose(std::string("event.") + name + "." + names().str(p->name)) = p->pk == PropKind::Bool ? bool_get(p, at) : word(at, p->pk);
    }
    if (auto* p = fn->return_prop; p && read) {
        const uint32_t v = b.loose(std::string("answer.") + name);
        if (p->pk == PropKind::Bool) bool_set(p, parms.data() + p->offset, v);
        else std::memcpy(parms.data() + p->offset, &v, std::min<size_t>(4, size_t(p->size())));
    }
    if (read) read(fn, parms.data());
}

// `call` runs in this world, for each row.
pcbench::Maker in_world(std::function<void(Bench&, Object* move, Object* pawn)> call) {
    return [call](Bench& b) {
        static std::unique_ptr<MoveWorld> world;
        world = std::make_unique<MoveWorld>(b);
        set_collision_world(world.get());
        b.answer = [&b](Object* object, const char* name, const Bench::Write& w, const Bench::Read& r) { answer(b, object, name, w, r); };
        auto *move = b.object("self"), *pawn = b.object("pawn");
        return [&b, call, move, pawn] {
            b.loose("traces") = b.loose("sweeps") = 0;
            call(b, move, pawn);
        };
    };
}
// A native that asks the world, called the way a script calls it. It takes no arguments.
pcbench::Maker native_in_world(const char* name) {
    return in_world([name](Bench& b, Object* move, Object*) {
        auto* fn = b.world.linker().find_function(move->cls, names().make(name));
        if (!fn) throw std::runtime_error(std::string("no script function ") + name);
        std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
        b.vm.call(move, fn, parms.data(), true);
        if (auto* p = fn->return_prop) b.loose("ret") = p->pk == PropKind::Bool ? bool_get(p, parms.data() + p->offset) : word(parms.data() + p->offset, p->pk);
    });
}
const pcbench::Register uncrouch("can_uncrouch", native_in_world("TestCanUnCrouch"));
const pcbench::Register pre("pre_move", in_world([](Bench& b, Object* move, Object* pawn) { pre_physics_move(b.world, pawn, move, b.number("dt")); }));
const pcbench::Register post("post_move", in_world([](Bench& b, Object* move, Object* pawn) { post_physics_move(b.world, pawn, move, b.number("dt")); }));
}  // namespace
