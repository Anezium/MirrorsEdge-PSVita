#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>

#include <limits>
#include <map>
#include <set>
#include <sstream>

#include "core/material.h"
#include "core/mesh.h"
#include "host/bc3_alpha.h"
#include "me_ad_material.h"
#include "me_material_parameters.h"
#include "vita/scene_file.h"

namespace amr::me {

namespace diffuse {

// Resolve the selected path of an instance, closest override first. Native
// permutation tables are needed only if a switch is actually encountered.
struct Inputs {
    Object* base;
    std::vector<Object*> instances;
    std::vector<std::vector<uint8_t>> tables;

    // Index overrides before lowering any pin. First insertion wins, including
    // scalar zero and black. The original property storage belongs to the linker.
    std::map<std::pair<std::string, uint64_t>, apt::Value> overrides;
    explicit Inputs(Object* material) : base(material) {
        while (instances.size() < 16 && apt::is_a(base, "MaterialInstance")) {
            instances.push_back(base);
            for (auto list : {"VectorParameterValues","ScalarParameterValues","TextureParameterValues"}) {
                auto rows = apt::property(base,list);
                for (int i = 0; i < rows.array().num; ++i) {
                    auto row = rows.element(i);
                    auto name = row.field("ParameterName").as<Name>(PropKind::Name);
                    auto v = row.field("ParameterValue");
                    if (name != Name{} && v.data &&
                        (std::strcmp(list,"TextureParameterValues") != 0 || v.object()))
                        overrides.emplace(std::make_pair(list,name_key(name)),v);
                }
            }
            base = apt::property(base, "Parent").object();
        }
    }

    apt::Value value(Object* e, const char* list, const char* fallback) const {
        const auto key = apt::property(e, "ParameterName").as<Name>(PropKind::Name);
        auto it = overrides.find({list,name_key(key)});
        if (it != overrides.end()) return it->second;
        return apt::property(e, fallback);
    }

    int setting(Object* e, bool mask = false) {
        if (tables.empty() && !instances.empty()) {
            tables.resize(instances.size());
            for (size_t i = 0; i < instances.size(); ++i) {
                auto* obj = instances[i];
                if (!apt::property(obj, "bHasStaticPermutationResource").flag()) continue;
                if (!obj->package || obj->export_index < 0 ||
                    !obj->package->read_native_export(obj->export_index, tables[i]))
                    throw std::runtime_error(obj->path() + ": missing switch table");
            }
        }
        const Name key = apt::property(e, "ParameterName").as<Name>(PropKind::Name);
        const int override_value = params::inherited(instances.size(), [&](size_t i) {
            return params::static_value(instances[i], tables[i], e, key, mask, true);
        });
        if (override_value >= 0) return override_value;
        if (!mask) return apt::property(e, "DefaultValue").flag();
        int bits = 0;
        for (auto k : {"DefaultA", "DefaultB", "DefaultG", "DefaultR"})
            bits = bits * 2 + int(apt::property(e, k).flag());
        return bits;
    }

    bool enabled(Object* e) { return setting(e) != 0; }

    static Object* pin(Object* node, const char* port) {
        return apt::property(node, port).field("Expression").object();
    }

    Object* selected(Object* n) {
        for (int d = 0; n && d < 16; ++d) {
            if (apt::is_a(n, "MaterialExpressionStaticSwitchParameter"))
                n = pin(n, enabled(n) ? "A" : "B");
            else if (apt::is_a(n, "MaterialExpressionLinearInterpolate") && pin(n, "A") == pin(n, "B"))
                n = pin(n, "A");
            else return n;
        }
        return nullptr;
    }

    bool color(Object* e, std::array<float, 3>& rgb) const {
        if (apt::is_a(e, "MaterialExpressionConstant3Vector")) {
            int i = 0;
            for (auto* key : {"R", "G", "B"})
                rgb[i++] = apt::property(e, key).as<float>(PropKind::Float);
        } else if (apt::is_a(e, "MaterialExpressionVectorParameter")) {
            rgb = value(e, "VectorParameterValues", "DefaultValue")
                      .as<std::array<float, 3>>(PropKind::Struct, {-1.f,-1.f,-1.f});
        } else if (apt::is_a(e, "MaterialExpressionConstant")) {
            rgb.fill(apt::property(e, "R").as<float>(PropKind::Float));
        } else return false;
        return std::all_of(rgb.begin(), rgb.end(), [](float x) { return x >= 0 && std::isfinite(x); });
    }
};

}  // namespace diffuse

// Bake the linear diffuse multiplier into the existing fragment tint.
// The moving cubemap and macro dirt remain separate from this base term.
inline void apply_diffuse_tint(vita::SceneMaterial& m, const MaterialInfo& info) {
    using diffuse::Inputs;
    using apt::is_a;
    if (info.blend != MaterialBlend::Opaque || info.has_loi_strength ||
        (m.flags & vita::kMaterialRunnerVision) || m.diffuse_gain() != 1.f) return;
    Inputs in(info.material);
    if (!in.base || !in.base->package || !in.base->package->summary().is_me()) return;
    auto* n = in.selected(Inputs::pin(in.base, "DiffuseColor"));
    if (!n) return;
    auto* a = Inputs::pin(n, "A");
    auto* b = Inputs::pin(n, "B");
    std::array<float, 3> color{};
    if (m.texture_index < 0) {
        if (info.texture) return;
        // A reflective wall may still have a perfectly defined solid base.
        if (is_a(n, "MaterialExpressionAdd") && is_a(a, "MaterialExpressionMultiply") &&
            is_a(Inputs::pin(a, "A"), "MaterialExpressionTextureSampleParameterCube") &&
            is_a(Inputs::pin(a, "B"), "MaterialExpressionVectorParameter"))
            n = in.selected(b);
        if (!in.color(n, color)) return;
    } else {
        if (!info.texture || !is_a(n, "MaterialExpressionMultiply")) return;
        if (is_a(b, "MaterialExpressionPower") &&
            is_a(Inputs::pin(b, "Base"), "MaterialExpressionStaticComponentMaskParameter")) {
            n = in.selected(a);
            if (!is_a(n, "MaterialExpressionMultiply")) return;
            a = Inputs::pin(n, "A");
            b = Inputs::pin(n, "B");
        }
        a = in.selected(a);
        b = in.selected(b);
        if (is_a(a, "MaterialExpressionTextureSample")) std::swap(a, b);
        if (!is_a(b, "MaterialExpressionTextureSample") ||
            in.value(b, "TextureParameterValues", "Texture").object() != info.texture ||
            !in.color(a, color)) return;
        if (color == std::array<float, 3>{1,1,1}) return;
    }
    m.flags |= vita::SceneMaterial::kBaseTint;
    std::copy(color.begin(), color.end(), m.loi_color);
}

}  // namespace amr::me

// Host-only lowering. Each expression is evaluated once per texel, while
// masks belong to the incoming edge (one sample can feed R, G and RGB).
namespace amr::me::graph {

using Vec = std::array<float, 4>;
using UV = std::array<float, 2>;
using Streams = std::array<UV, 4>;

enum class Op {
    Constant, Coord, Sample, Mask, Append, Add, Subtract, Multiply, Divide, Lerp,
    Invert, Clamp, Power, Dot, Desaturate, Min, Max, Abs, Frac, Fresnel, Cube, Vertex, View, Greater, Equal
};

constexpr unsigned vertex_input = 1u << 4;
constexpr unsigned view_input = 1u << 5;

struct Node {
    Op op;
    int a = 0, b = 0, c = 0;
    Vec value{};
    int width = 1;
    unsigned streams = 0;
    bool clamp_u = false, clamp_v = false;
};

inline Vec scalar(float v) { return {v,v,v,v}; }

struct Program {
    std::vector<Node> code;
    std::vector<Object*> textures;
    // Channel provenance is transactional with its pin; never treat a texture
    // as control-only if DiffuseColor/EmissiveColor failed and rolled back.
    std::set<Object*> controls, rgb_inputs;
    bool control_only(Object* t) const { return !color_error && controls.count(t) && !rgb_inputs.count(t); }
    int color = -1, alpha = -1, emission = -1;
    int glow = -1;  // EmissiveColor next to a DiffuseColor, when it can be baked
    bool color_error = false, alpha_error = false;
    bool complete() const { return !color_error && !alpha_error; }
    bool reflection = false, fresnel = false, masked = false, emitter = false;
    float clip = .5f;
    std::string trace, error;

    int emit(Node n) {
        auto pin = [&](int i) -> const Node& { return code.at(i); };
        switch (n.op) {
        case Op::Vertex: n.width = 4; n.streams = vertex_input; break;
        case Op::View: n.width = 4; n.streams = view_input; break;
        case Op::Constant: case Op::Cube: case Op::Fresnel: break;
        case Op::Coord: n.width = 2; n.streams = 1u << n.a; break;
        case Op::Sample: n.width = 4; n.streams = pin(n.a).streams; break;
        case Op::Mask:
            n.streams = pin(n.a).streams;
            n.width = 0;
            for (int i = 0; i < 4; ++i) n.width += (n.b >> i) & 1;
            if (!n.width) throw std::runtime_error("empty component mask");
            break;
        case Op::Invert: case Op::Abs: case Op::Frac:
            n.width = pin(n.a).width; n.streams = pin(n.a).streams;
            break;
        default:
            n.width = std::max(pin(n.a).width, pin(n.b).width);
            n.streams = pin(n.a).streams | pin(n.b).streams;
            if (n.op == Op::Lerp || n.op == Op::Clamp) n.streams |= pin(n.c).streams;
            if (n.op == Op::Dot) n.width = 1;
            if (n.op == Op::Append) n.width = std::min(4, pin(n.a).width + pin(n.b).width);
            break;
        }
        code.push_back(n);
        return int(code.size()) - 1;
    }

    int constant(float x) { return emit({Op::Constant,0,0,0,scalar(x)}); }
    int select(int input, int bits) { return bits ? emit({Op::Mask,input,bits}) : input; }

    // Scratch registers live for the duration of a bake, never on Vita.
    bool evaluate(const Streams& uv, const std::vector<ads::Plane>& images,
                  std::vector<Vec>& reg, float facing = -1.f, Vec vertex = scalar(1),
                  float depth = NAN) const {
        bool valid = true;
        reg.resize(code.size());
        for (size_t j = 0; j < code.size(); ++j) {
            const auto& n = code[j];
            auto& out = reg[j];
            if (n.op == Op::View) {
                if (std::isnan(depth)) throw std::logic_error("view-dependent graph evaluated offline");
                // Clip z is w minus the near plane (10 units in this game).
                out = n.b ? Vec{NAN,NAN,depth-10.f,depth} : scalar(NAN);
                continue;
            }
            if (n.op == Op::Vertex) { out = vertex; continue; }
            if (n.op == Op::Constant || n.op == Op::Cube) { out = n.value; continue; }
            if (n.op == Op::Fresnel) {
                // Midpoint of the authored facing/grazing range when the
                // camera is unknown. Tests can supply the actual N.V.
                out = scalar(facing < 0 ? .5f : std::pow(1.f-std::clamp(facing,0.f,1.f),n.value[0]));
                continue;
            }
            if (n.op == Op::Coord) {
                out = {uv[n.a][0]*n.value[0],uv[n.a][1]*n.value[1],0,0};
                continue;
            }
            const auto& a = reg[n.a];
            if (n.op == Op::Sample) {
                if (!std::isfinite(a[0]) || !std::isfinite(a[1])) {
                    valid = false;
                    out = scalar(NAN);
                    continue;
                }
                const auto& p = images.at(n.b);
                float u = n.clamp_u ? a[0] : a[0]-std::floor(a[0]);
                float v = n.clamp_v ? a[1] : a[1]-std::floor(a[1]);
                for (int k = 0; k < 4; ++k)
                    out[k] = p.sample(u,v,k,n.clamp_u,n.clamp_v);
                continue;
            }
            if (n.op == Op::Mask) {
                out = {};
                int i = 0;
                for (int k = 0; k < 4; ++k) if (n.b & (1<<k)) out[i++] = a[k];
                if (i == 1) out = scalar(out[0]);
                continue;
            }
            const auto& b = reg[n.b];
            const auto& c = reg[n.c];
            if (n.op == Op::Dot) {
                float sum = 0;
                for (int k = 0; k < std::max(code[n.a].width,code[n.b].width); ++k) sum += a[k]*b[k];
                out = scalar(sum);
                continue;
            }
            for (int k = 0; k < 4; ++k) {
                switch (n.op) {
                case Op::Append:
                    out[k] = k < code[n.a].width ? a[k] : k < n.width ? b[k-code[n.a].width] : 0.f;
                    break;
                case Op::Greater: out[k] = a[0]>=b[0]; break;
                case Op::Equal: out[k] = std::abs(a[0]-b[0])<=n.value[0]; break;
                case Op::Add: out[k] = a[k]+b[k]; break;
                case Op::Subtract: out[k] = a[k]-b[k]; break;
                case Op::Multiply: out[k] = a[k]*b[k]; break;
                case Op::Divide: out[k] = b[k] ? a[k]/b[k] : 0; break;
                case Op::Lerp: out[k] = a[k]+(b[k]-a[k])*c[k]; break;
                case Op::Invert: out[k] = 1-a[k]; break;
                case Op::Clamp: out[k] = std::min(std::max(a[k],b[k]),c[k]); break;
                case Op::Power: out[k] = std::pow(std::max(0.f,a[k]),b[k]); break;
                case Op::Min: out[k] = std::min(a[k],b[k]); break;
                case Op::Max: out[k] = std::max(a[k],b[k]); break;
                case Op::Abs: out[k] = std::abs(a[k]); break;
                case Op::Frac: out[k] = a[k]-std::floor(a[k]); break;
                case Op::Desaturate: {
                    float l = a[0]*n.value[0]+a[1]*n.value[1]+a[2]*n.value[2];
                    out[k] = a[k]+(l-a[k])*b[0];
                    break;
                }
                default: throw std::logic_error("unhandled material operation");
                }
            }
        }
        return valid;
    }
};

// GOG FLocalVertexFactory::InitRHI, 0xf802a4 .. 0xf80389. Components
// start at +0x1f4, stride 12. Fill slots through TEXCOORD3 with the
// descriptor at +0x1e8 + 12*NumTexCoords, i.e. the last real stream.
inline int stream(int requested, int count) {
    return std::min(requested, std::max(0,count-1));
}

struct Compiler {
    diffuse::Inputs inputs;
    Program p;
    std::map<Object*, int> registers;
    std::ostringstream trace;
    bool control_root = false;
    explicit Compiler(Object* obj) : inputs(obj) {}

    static float number(Object* o, const char* key, float fallback = 0) {
        return apt::property(o,key).as<float>(PropKind::Float,fallback);
    }

    int pin(Object* obj, const char* name, float fallback = 0, bool control = false) {
        const auto edge = apt::property(obj,name);
        auto* e = edge.field("Expression").object();
        if (!e) return p.constant(fallback);
        int bits = 0;
        if (edge.field("Mask").as<int>(PropKind::Int)) {
            for (auto k : {"MaskA","MaskB","MaskG","MaskR"})
                bits = bits*2 + (edge.field(k).as<int>(PropKind::Int) != 0);
        }
        auto [it, fresh] = registers.emplace(e,-1);
        if (fresh) {
            if (registers.size() > 512) throw std::runtime_error("graph limit");
            it->second = expression(e);
        }
        if (it->second < 0) throw std::runtime_error("cyclic graph");
        const auto& node = p.code[it->second];
        if (node.op == Op::Sample) {
            auto* texture = p.textures[node.b];
            if (control_root || control || (bits && (bits & 7) != 7)) p.controls.insert(texture);
            else p.rgb_inputs.insert(texture);
        }
        if (bits) {
            trace << " #" << e->export_index+1 << '.';
            for (int k=0;k<4;++k) if (bits & (1<<k)) trace << "RGBA"[k];
        }
        return p.select(it->second,bits);
    }

    int expression(Object* e) {
        using apt::property;
        const auto cls = apt::type_name(e);
        const auto type = cls.substr(std::min(cls.size(),sizeof("MaterialExpression")-1));
        trace << ' ' << type << '#' << e->export_index+1;
        if (type == "StaticSwitchParameter") {
            bool yes = inputs.enabled(e);
            trace << '=' << yes;
            return pin(e,yes ? "A" : "B");
        }
        if (type == "StaticComponentMaskParameter" || type == "ComponentMask") {
            int bits = 0;
            if (type == "StaticComponentMaskParameter") bits = inputs.setting(e,true);
            else for (auto k : {"A","B","G","R"}) bits = bits*2 + property(e,k).flag();
            int input = pin(e,"Input",0,(bits & 7)!=7);
            return p.emit({Op::Mask,input,bits});
        }
        if (type == "TextureCoordinate") {
            int ch = property(e,"CoordinateIndex").as<int>(PropKind::Int);
            if (ch < 0 || ch > 3) throw std::runtime_error("invalid UV");
            Vec scale{number(e,"UTiling",1),number(e,"VTiling",1)};
            if (!std::isfinite(scale[0]) || !std::isfinite(scale[1]))
                throw std::runtime_error("non-finite UV tiling");
            trace << "=UV" << ch << '*' << scale[0] << ',' << scale[1];
            return p.emit({Op::Coord,ch,0,0,scale});
        }
        // Camera-facing tangent-space view has xy=0, hence no parallax
        // offset at this representative angle. Keep the authored UV input.
        if (type == "BumpOffset") {
            trace << "=facing";
            return inputs.pin(e,"Coordinate") ? pin(e,"Coordinate") : p.emit({Op::Coord,0,0,0,{1,1}});
        }
        // Screen reads are runtime dependencies, not texture assets or a
        // constant alpha. They must never be reduced to white by a baker.
        if (type == "SceneTexture" || type == "DepthBiasedAlpha" ||
            type == "ScreenPosition" || type == "SceneDepth")
            return p.emit({Op::View,0,type == "ScreenPosition" && !property(e,"ScreenAlign").flag()});
        if (type == "If") {
            int a=pin(e,"A"), b=pin(e,"B");
            int greater=p.emit({Op::Greater,a,b});
            int choice=p.emit({Op::Lerp,pin(e,"ALessThanB"),pin(e,"AGreaterThanB"),greater});
            if (!inputs.pin(e,"AEqualsB")) return choice;
            int equal=p.emit({Op::Equal,a,b,0,{number(e,"EqualsThreshold",.00001f)}});
            return p.emit({Op::Lerp,choice,pin(e,"AEqualsB"),equal});
        }
        if (type == "VertexColor" || type == "MeshEmitterVertexColor") {
            if (type == "MeshEmitterVertexColor") p.emitter = true;
            return p.emit({Op::Vertex});
        }
        if (type == "ReflectionVector") {
            p.reflection = true;
            return p.emit({Op::Constant,0,0,0,{0,0,1,0},3});
        }
        if (type == "Fresnel") {
            p.fresnel = true;
            return p.emit({Op::Fresnel,0,0,0,{number(e,"Exponent",3)}});
        }
        if (apt::is_a(e,"MaterialExpressionTextureSample")) {
            auto* t = inputs.value(e,"TextureParameterValues","Texture").object();
            if (!t) throw std::runtime_error("missing texture");
            trace << '=' << names().str(t->name);
            if (apt::is_a(t,"TextureCube") || type == "TextureSampleParameterCube") {
                // Neutral incident radiance proxy. Keep the actual graph's
                // reflection weights, tint, exponent and desaturation.
                p.reflection = true;
                return p.emit({Op::Cube,0,0,0,{.18f,.18f,.18f,1},4});
            }
            if (!is_level_texture(t)) throw std::runtime_error("non-2D texture");
            int uv = inputs.pin(e,"Coordinates") ? pin(e,"Coordinates") :
                p.emit({Op::Coord,0,0,0,{1,1}});
            auto it = std::find(p.textures.begin(),p.textures.end(),t);
            int i = int(it-p.textures.begin());
            if (it == p.textures.end()) p.textures.push_back(t);
            auto clamps = [&](const char* axis) {
                auto* prop = t->cls->find_prop(names().make(axis));
                if (!prop || prop->pk != PropKind::Byte || !prop->ref ||
                    prop->ref->kind != ObjKind::Enum || !t->props) return false;
                const auto& modes = static_cast<const Enum*>(prop->ref)->values;
                const auto index = t->props[prop->offset];
                return index < modes.size() && modes[index] == names().make("TA_Clamp");
            };
            Node sample{Op::Sample,uv,i};
            sample.clamp_u = clamps("AddressX");
            sample.clamp_v = clamps("AddressY");
            return p.emit(sample);
        }
        if (type == "ScalarParameter")
            return p.constant(inputs.value(e,"ScalarParameterValues","DefaultValue").as<float>(PropKind::Float));
        if (type == "VectorParameter")
            return p.emit({Op::Constant,0,0,0,
                inputs.value(e,"VectorParameterValues","DefaultValue").as<Vec>(PropKind::Struct),4});
        if (type == "Constant") return p.constant(number(e,"R"));
        if (type == "Constant2Vector" || type == "Constant3Vector" || type == "Constant4Vector")
            return p.emit({Op::Constant,0,0,0,
                {number(e,"R"),number(e,"G"),number(e,"B"),number(e,"A")},type[8]-'0'});
        if (type == "LinearInterpolate") {
            int a=pin(e,"A"), b=pin(e,"B",1);
            // Equal expressions with different pin masks are not identical.
            if (a == b) return a;
            return p.emit({Op::Lerp,a,b,pin(e,"Alpha",.5f)});
        }
        if (type == "SquareRoot")
            return p.emit({Op::Power,pin(e,"Input"),p.constant(.5f)});
        if (type == "Power")
            return p.emit({Op::Power,pin(e,"Base"),pin(e,"Exponent",number(e,"ConstExponent",2))});
        if (type == "Desaturation")
            return p.emit({Op::Desaturate,pin(e,"Input"),pin(e,"Percent",1),0,
                property(e,"LuminanceFactors").as<Vec>(PropKind::Struct,{.3f,.59f,.11f,0})});
        if (type == "Clamp") {
            // An unconnected bound is no bound at all.
            int x=pin(e,"Input");
            if (inputs.pin(e,"Min")) x=p.emit({Op::Max,x,pin(e,"Min")});
            if (inputs.pin(e,"Max")) x=p.emit({Op::Min,x,pin(e,"Max")});
            return x;
        }
        if (type == "ConstantClamp")
            return p.emit({Op::Clamp,pin(e,"Input"),pin(e,"Min",number(e,"Min")),
                           pin(e,"Max",number(e,"Max",1))});
        if (type == "OneMinus" || type == "Abs" || type == "Frac")
            return p.emit({type=="OneMinus" ? Op::Invert : type=="Abs" ? Op::Abs : Op::Frac,pin(e,"Input")});
        static const std::map<std::string,Op> binary{
            {"Add",Op::Add},{"Multiply",Op::Multiply},{"Subtract",Op::Subtract},{"Divide",Op::Divide},
            {"AppendVector",Op::Append},{"DotProduct",Op::Dot},{"Min",Op::Min},{"Max",Op::Max}};
        if (auto it = binary.find(type); it != binary.end())
            return p.emit({it->second,pin(e,"A"),pin(e,"B")});
        throw std::runtime_error("unsupported "+cls);
    }

    Program compile(MaterialBlend blend) {
        auto* base = inputs.base;
        if (!apt::is_a(base,"Material")) { p.color_error = true; p.error = "missing master"; return p; }
        // A pin is transactional. Only its trace survives a failed walk or
        // a separate, runtime emissive branch.
        auto root = [&](const char* name, bool& failed) {
            if (!inputs.pin(base,name)) return -1;
            trace << ' ' << name << ':';
            auto saved = p;
            auto saved_registers = registers;
            std::string error;
            try {
                return pin(base,name);
            } catch (const std::runtime_error& ex) {
                error = std::string(name)+"="+ex.what()+" ";
                trace << " diagnostic=" << error;
            }
            p = std::move(saved);
            registers = std::move(saved_registers);
            failed = true;
            p.error += error;
            return -1;
        };
        p.masked = blend == MaterialBlend::Masked;
        p.clip = number(base,"OpacityMaskClipValue",.5f);
        if (p.masked || blend == MaterialBlend::Translucent) {
            control_root = true;
            p.alpha = root(p.masked ? "OpacityMask" : "Opacity",p.alpha_error);
            control_root = false;
        }
        p.color = root("DiffuseColor",p.color_error);
        if (p.color < 0 && !p.color_error) {
            p.emission = root("EmissiveColor",p.color_error);
            p.color = p.emission;
        } else if (inputs.pin(base,"EmissiveColor")) {
            auto plain = p;
            auto plain_registers = registers;
            bool failed = false;
            const int id = root("EmissiveColor",failed);
            if (id >= 0 && !p.emitter && !(p.code[id].streams & view_input) &&
                (p.code[id].op != Op::Constant || std::max({p.code[id].value[0],p.code[id].value[1],p.code[id].value[2]}) > 0)) {
                p.glow = id;
                // These describe the base colour only.
                p.controls = std::move(plain.controls);
                p.rgb_inputs = std::move(plain.rgb_inputs);
                p.reflection = plain.reflection;
                p.fresnel = plain.fresnel;
            } else {
                p = std::move(plain);
                registers = std::move(plain_registers);
            }
            trace << " separate-emission";
        }
        if (p.alpha >= 0) {
            const unsigned dependencies=p.code[p.alpha].streams;
            if (dependencies & view_input) trace << " coverage=view";
            else if (dependencies & vertex_input) trace << (p.emitter ? " coverage=emitter" : " coverage=vertex");
            else if (dependencies) trace << " coverage=texture";
            else trace << " coverage=scalar";
        }
        p.trace = trace.str();
        return std::move(p);
    }
};

inline Streams vertex_uv(const RenderMesh& mesh, unsigned i) {
    const auto& v = mesh.vertices.at(i);
    Streams result{};
    result[0] = {v.u,v.v};
    result[1] = {v.u2,v.v2};
    for (int k = 2; k < 4; ++k)
        if (mesh.num_tex_coords > unsigned(k)) result[k] = mesh.uv(i,k);
    for (int k = 1; k < 4; ++k)
        result[k] = result[stream(k,mesh.num_tex_coords)];
    return result;
}

// Rasterize in the non-overlapping lightmap chart. Other UVs are attributes,
// never substituted for each other. Extend chart edges into the padding.
inline std::vector<Streams> chart(const RenderMesh& mesh, unsigned first, unsigned count,
                                  int channel, int w, int h, std::vector<Vec>* colors = nullptr) {
    if (channel < 0 || channel >= 4 || w <= 0 || h <= 0 ||
        w > std::numeric_limits<int>::max()/h || count%3 ||
        first > mesh.indices.size() || count > mesh.indices.size()-first) return {};
    const size_t end = size_t(first)+count;
    for (size_t j=first; j<end; ++j) {
        const auto i = mesh.indices[j];
        if (i >= mesh.vertices.size() || (mesh.num_tex_coords >= 3 && i >= mesh.more_uvs[0].size()) ||
            (mesh.num_tex_coords >= 4 && i >= mesh.more_uvs[1].size()) ||
            (colors && i >= mesh.vertex_colors.size())) return {};
        const auto uv = vertex_uv(mesh,i);
        for (auto x : uv[channel])
            if (!std::isfinite(x) || x < -1e-4f || x > 1.f+1e-4f) return {};
    }
    std::vector<Streams> table(w*h);
    if (colors) colors->resize(w*h);
    std::vector<int> queue;
    std::vector<bool> filled(w*h);
    for (size_t j = first; j < end; j += 3) {
        const auto a = vertex_uv(mesh,mesh.indices.at(j));
        const auto b = vertex_uv(mesh,mesh.indices.at(j+1));
        const auto c = vertex_uv(mesh,mesh.indices.at(j+2));
        auto u = a[channel], v = b[channel], t = c[channel];
        float dx = v[0]-u[0], dy = v[1]-u[1], ex = t[0]-u[0], ey = t[1]-u[1];
        float det = dx*ey-dy*ex;
        if (std::abs(det) < 1e-12f) continue;
        int left = std::max(0,int(w*std::min({u[0],v[0],t[0]})));
        int top = std::max(0,int(h*std::min({u[1],v[1],t[1]})));
        int right = std::min(w-1,int(w*std::max({u[0],v[0],t[0]})));
        int bottom = std::min(h-1,int(h*std::max({u[1],v[1],t[1]})));
        for (int y=top; y<=bottom; ++y) for (int x=left; x<=right; ++x) {
            float s=(x+.5f)/w-u[0], r=(y+.5f)/h-u[1];
            float f=(s*ey-r*ex)/det, g=(dx*r-dy*s)/det;
            if (f < -1e-6f || g < -1e-6f || f+g > 1.f+1e-6f) continue;
            int id=y*w+x;
            auto assign = [&](float& dest, float value) {
                if (!std::isfinite(value) || (filled[id] && std::abs(dest-value)>1e-4f)) return false;
                dest=value;
                return true;
            };
            if (colors) {
                for (int k=0;k<4;++k) {
                    auto component = [&](int corner) {
                        auto packed = mesh.vertex_colors.at(mesh.indices.at(j+corner));
                        return float((packed >> (k==3 ? 24 : 16-8*k)) & 255)/255;
                    };
                    if (!assign((*colors)[id][k],(1-f-g)*component(0)+f*component(1)+g*component(2)))
                        return {};
                }
            }
            for (int k=0;k<4;++k) for (int d=0;d<2;++d)
                if (!assign(table[id][k][d],(1-f-g)*a[k][d]+f*b[k][d]+g*c[k][d])) return {};
            if (!filled[id]) queue.push_back(id);
            filled[id]=true;
        }
    }
    if (queue.empty()) return {};
    for (size_t j=0;j<queue.size();++j) {
        int i=queue[j];
        auto fill = [&](int to) {
            if (filled[to]) return;
            filled[to]=true;
            table[to]=table[i];
            if (colors) (*colors)[to]=(*colors)[i];
            queue.push_back(to);
        };
        if (i%w) fill(i-1);
        if (i%w+1<w) fill(i+1);
        if (i>=w) fill(i-w);
        if (i+w<w*h) fill(i+w);
    }
    return table;
}

inline void pack_alpha(TextureData& t, std::vector<float> coverage) {
    for (auto& m : t.mips) {
        int w=m.width, h=m.height;
        std::vector<uint8_t> data(m.data.size()*2);
        for (int y=0;y<h;y+=4) for (int x=0;x<w;x+=4) {
            int offset=(y/4*(w/4)+x/4)*16;
            uint8_t bytes[16];
            for (int j=0;j<16;++j)
                bytes[j]=uint8_t(std::lround(255*coverage[(y+j/4)*w+x+j%4]));
            encode_bc3_alpha(bytes,data.data()+offset);
            std::memcpy(data.data()+offset+8,m.data.data()+offset/2,8);
        }
        m.data.swap(data);
        m.bulk_count=m.bulk_size=int(m.data.size());
        for (int y=0;y<h;y+=2) for (int x=0;x<w;x+=2) {
            int i=y*w+x;
            coverage[(y/2)*(w/2)+x/2] = (coverage[i]+coverage[i+1]+coverage[i+w]+coverage[i+w+1])*.25f;
        }
    }
    t.format=TextureFormat::DXT5;
}

struct Result {
    MaterialCoordinates uv;
    TextureData image;
    std::optional<float> opacity;
    float emission = 0;  // add to the irradiance of the surface
    Vec solid{};
    bool valid = false;
};

inline unsigned streams(const Program& p, int count) {
    unsigned used = 0;
    for (auto id : {p.color,p.alpha,p.glow}) if (id >= 0) used |= p.code[id].streams;
    unsigned bound = used & (vertex_input | view_input);
    for (int i=0;i<4;++i) if (used & (1u<<i)) bound |= 1u<<stream(i,count);
    return bound;
}

// Haze cards multiply the frame by a graph of the pixel depth alone. Reduce
// it to 1 + slope * max(depth - start, 0), or nothing if it is anything else.
struct DepthGain { float slope, start; };
inline std::optional<DepthGain> depth_gain(const Program& p) {
    if (!p.complete() || p.color < 0 || p.alpha >= 0 || p.glow >= 0 || !p.textures.empty() ||
        p.code[p.color].streams != view_input) return {};
    std::vector<Vec> reg;
    auto at = [&](float depth) {
        p.evaluate({},{},reg,-1,scalar(1),depth);
        const auto& c=reg[p.color];
        return c[0]==c[1] && c[1]==c[2] ? c[0] : NAN;
    };
    const float slope=(at(65536)-at(32768))/32768;
    if (!(slope > 0)) return {};
    const DepthGain gain{slope,32768-(at(32768)-1)/slope};
    if (gain.start < 0) return {};
    for (float w=16; w<=65536; w*=1.1f) {
        const float expected=1+slope*std::max(w-gain.start,0.f);
        if (!(std::abs(at(w)-expected) <= 1e-3f*expected)) return {};
    }
    return gain;
}

// The renderer draws base * (light + emission). Fit D*light + E to it: exact
// under a middling light, and everywhere when E has the hue of D.
inline float fit_emission(std::vector<float>& base, const std::vector<float>& glow, bool shaded) {
    constexpr float light = .5f, most = 8;
    float d=0, e=0, peak=0;
    for (size_t i=0;i<base.size();++i) {
        d+=base[i]; e+=glow[i];
        peak=std::max(peak,base[i]*light+glow[i]);
    }
    d/=base.size(); e/=base.size();
    float amount=0;
    if (shaded) {
        // Keep the base bright enough for BC1, and at most one.
        amount=std::min(e/std::max(d,1e-3f),(d*light+e)/.1f-light);
        amount=std::ceil(std::clamp(std::max(amount,peak-light),0.f,most)*16)/16;
    }
    for (size_t i=0;i<base.size();++i)
        base[i]=shaded ? (base[i]*light+glow[i])/(light+amount) : base[i]+glow[i];
    return amount;
}

template<class Load>
Result bake(const Program& p, Load load, int limit, const RenderMesh* mesh = nullptr,
            unsigned first = 0, unsigned count = 0, Vec factor = scalar(1), bool vertex_lit = false,
            bool shaded = true) {
    Result out;
    if (!p.complete() || (p.color < 0 && p.alpha < 0)) return out;
    // The vertex-lit shader multiplies encoded texture colour. Keep linear
    // tint out of that path, even when the graph reduces to a single colour.
    if (vertex_lit || p.glow >= 0) factor=scalar(1);
    int channels = mesh ? mesh->num_tex_coords : 2;
    unsigned used = streams(p,channels);
    if (used & view_input) return out;
    const bool vertex = used & vertex_input;
    if (vertex && (!mesh || p.emitter || mesh->vertex_colors.size()!=mesh->vertices.size())) return out;
    const bool mixed = vertex || (used & (used-1)) != 0;
    for (int i=0;i<4;++i) if (used & (1u<<i)) out.uv.channel = i;
    if (mixed) {
        if (!mesh || mesh->lightmap_channel < 0 || mesh->lightmap_channel >= 4 ||
            unsigned(mesh->lightmap_channel) >= mesh->num_tex_coords) return out;
        out.uv.channel = mesh->lightmap_channel;
    }
    std::vector<ads::Plane> sources;
    int w=4,h=4;
    for (auto* tex : p.textures) {
        sources.emplace_back(load(tex));
        w=std::max(w,sources.back().w);
        h=std::max(h,sources.back().h);
    }
    // Preserve native tiling for a common coordinate, including non-unit
    // and anisotropic scales. Different layers are evaluated independently.
    UV scale{};
    bool simple=true, seen_coord=false, clamped_u=false, clamped_v=false;
    auto coord = [&](int id) { return id>=0 && p.code[id].op==Op::Coord; };
    for (const auto& n : p.code) {
        switch (n.op) {
        case Op::Coord: {
            UV s{n.value[0],n.value[1]};
            if (!std::isfinite(s[0]) || !std::isfinite(s[1])) return {};
            if (seen_coord && scale!=s) simple=false;
            scale=s;
            seen_coord=true;
            break;
        }
        case Op::Sample:
            if (n.clamp_u) clamped_u=true;
            if (n.clamp_v) clamped_v=true;
            break;
        case Op::Constant: case Op::Fresnel: case Op::Cube:
        case Op::Vertex: case Op::View: break;
        case Op::Mask: case Op::Invert: case Op::Abs: case Op::Frac:
            if (coord(n.a)) simple=false;
            break;
        default:
            if (coord(n.a) || coord(n.b) || ((n.op==Op::Lerp || n.op==Op::Clamp) && coord(n.c)))
                simple=false;
        }
    }
    if ((clamped_u && scale[0] != 1.f) || (clamped_v && scale[1] != 1.f)) simple=false;
    if (simple && seen_coord && !mixed && !coord(p.color) && !coord(p.alpha) && scale[0] && scale[1]) {
        out.uv.u=scale[0]; out.uv.v=scale[1];
    }
    if (mixed || (used && sources.empty())) w=h=limit;
    if (w<4 || h<4 || (w&(w-1)) || (h&(h-1)) ||
        w > std::numeric_limits<int>::max()/3/h) return out;
    std::vector<Vec> colors;
    auto table = mixed ? chart(*mesh,first,count,out.uv.channel,w,h,vertex ? &colors : nullptr) : std::vector<Streams>{};
    if (mixed && table.empty()) return out;
    const bool pack = p.alpha >= 0 && (p.masked || p.code[p.alpha].streams);
    std::vector<Vec> reg;
    std::vector<float> rgb(w*h*3), alpha(pack ? w*h : 0), glow(p.glow >= 0 ? w*h*3 : 0);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        int i=y*w+x;
        Streams uv;
        if (mixed) uv=table[i];
        else uv.fill({(x+.5f)/w/out.uv.u,(y+.5f)/h/out.uv.v});
        if (!p.evaluate(uv,sources,reg,-1,vertex ? colors[i] : scalar(1))) return {};
        auto color=p.color>=0 ? reg[p.color] : scalar(1);
        for (int k=0;k<3;++k) {
            if (!std::isfinite(color[k])) return {};
            out.solid[k]=std::max(0.f,color[k]);
            // Preserve a separable uniform multiplier in the renderer's
            // linear tint, so values above one survive BC1 quantization.
            rgb[i*3+k]=factor[k] > 0 ? std::clamp(color[k]/factor[k],0.f,1.f) : 0.f;
            if (p.glow >= 0) {
                const float e=reg[p.glow][k];
                if (!std::isfinite(e)) return {};
                glow[i*3+k]=std::max(0.f,e);
            }
        }
        if (p.alpha >= 0) {
            float a=reg[p.alpha][0];
            if (!std::isfinite(a)) return {};
            a=std::clamp(a,0.f,1.f);
            if (p.masked && p.clip>0 && p.clip<1)
                a=.5f*(a<p.clip ? a/p.clip : 1+(a-p.clip)/(1-p.clip));
            if (pack) alpha[i]=a;
            else out.opacity=a;
        }
    }
    if (p.glow >= 0) {
        out.emission=fit_emission(rgb,glow,shaded);
        std::copy_n(rgb.begin(),3,out.solid.begin());
        for (auto& c : rgb) c=std::min(c,1.f);
    }
    if (used || pack || vertex_lit) {
        out.image=encode_linear_bc1("Graph",std::move(rgb),w,h);
        if (pack) pack_alpha(out.image,std::move(alpha));
    }
    out.valid=true;
    return out;
}

} // namespace amr::me::graph
