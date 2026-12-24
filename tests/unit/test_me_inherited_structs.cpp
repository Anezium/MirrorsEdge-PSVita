// A struct that a package saves in part keeps the other members of its class: UStructProperty::SerializeItem of the PC
// (0x01154cb0) reads over the inherited value. The values below are those of the player's own packages, resolved that way
// by a second reader (inherit.py), not by our loader.
#include <cmath>
#include <cstdlib>
#include <string>

#include "core/instance.h"
#include "core/linker.h"
#include "core/particle_source.h"
#include "test.h"

using namespace amr;

namespace {

double number(apt::Value v) {
    if (!v.property) return NAN;
    if (v.property->pk == PropKind::Byte) return v.as<uint8_t>(PropKind::Byte);
    if (v.property->pk == PropKind::Bool) return v.flag(false);
    return v.as<float>(PropKind::Float, NAN);
}

struct Expected { const char *object, *structure, *member; double value; };

}  // namespace

TEST(me_inherited_struct_members_of_the_game_packages) {
    const char* plain = std::getenv("ME_PLAZA_PLAIN");
    if (!plain) return amrtest::skip("set ME_PLAZA_PLAIN to the unpacked packages of the game");
    Linker lk;
    for (const char* name : {"Core", "Engine", "GameFramework", "Ts", "Tp", "TdGame"}) {
        std::string why;
        auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", &why);
        CHECK(pkg);
        if (!pkg) return;
        lk.add_package(std::move(pkg));
    }
    CHECK(lk.link());
    CHECK(instantiate_all(lk, nullptr));
    const auto check = [&](const Expected& e) {
        const Object* object = lk.find(e.object);
        const double got = object ? number(apt::property(object, e.structure).field(e.member)) : NAN;
        if (!(std::fabs(got - e.value) < 1e-5)) std::printf("    %s.%s.%s: %g, PC %g\n", e.object, e.structure, e.member, got, e.value);
        CHECK(std::fabs(got - e.value) < 1e-5);
    };
    for (const char* who : {"Assault", "PatrolCop", "PatrolCop_Remington", "SupportCop"}) {
        const std::string move = std::string("TdGame.Default__TdMove_Melee_") + who;
        for (const auto& [member, value] : {std::pair{"HitAngle", 75.}, {"AttackSpeed", 1.}, {"RotationSpeed", 360.},
                                            {"RotationLimitAngle", 180.}, {"HitDetectionStartTime", -1.}, {"PredictionTime", -.1}})
            check({move.c_str(), "GenericAttackProperties", member, value});
    }
    for (const Expected& e : {
             Expected{"TdGame.Default__TdMove_Melee_SupportCop", "GenericAttackProperties", "HitRange", 150},
             {"TdGame.Default__AITemplate_Assault_Neostead", "HorizontalOffset_Max", "Far", 200},
             {"TdGame.Default__AITemplate_Assault_Neostead", "OffsetThreshold", "Far", 130},
             {"TdGame.Default__AITemplate_PatrolCop_Remington", "HorizontalOffset_Max", "Far", 200},
             {"TdGame.Default__AITemplate_Support", "OffsetThreshold", "Near", 40},
             {"TdGame.Default__AITemplate_Support", "OffsetThreshold", "Medium", 70},
             {"TdGame.Default__TdMove_Jump", "AiAimPenalties", "Hard", 1},
             {"TdGame.Default__TdHudEffect_FallDamage", "Blur", "FadeInDuration", .2},
             {"TdGame.Default__TdHudEffect_FallDamage", "Blur", "FocusDistance", -500},
             {"TdGame.CH_Materials.M_Eyes", "SpecularPower", "Constant", 15},
             {"TdGame.CH_TKY_Crim_Fixer.unlitAlpha", "Opacity", "Constant", 1},
             {"TdGame.A_Bodyfalls.AI.Long_Med.SoundNodeAttenuation_0", "MinRadius", "Op", 2},
             {"TdGame.A_Bodyfalls.AI.Long_Med.SoundNodeAttenuation_0", "MinRadius", "LookupTableNumElements", 2},
             {"TdGame.A_Bodyfalls.AI.Long_Med.SoundNodeAttenuation_0", "MinRadius", "LookupTableChunkSize", 2},
             {"TdGame.Default__TdBagKActor.StaticMeshComponent0", "RBCollideWithChannels", "GameplayPhysics", 1}})
        check(e);
}
