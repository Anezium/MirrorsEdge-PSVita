#pragma once
// The actor factories of a level that make a thing, not a man.
namespace amr {
class Vm;
struct Object;
struct Rot3;
struct Vec3;

// Makes what `factory` describes at this place. False when the class of the factory is not one of these.
// `actor` is null when the factory names nothing to make.
bool me_factory_create(Vm& vm, Object* factory, const Vec3& at, const Rot3& rotation, Object*& actor);
}  // namespace amr
