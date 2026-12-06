#include "blood_policy.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
int failures = 0;

void check(bool ok, const char* msg, int line) {
    if (!ok) {
        std::fprintf(stderr, "FAIL (%d): %s\n", line, msg);
        ++failures;
    }
}
#define CHECK(cond) check((cond), #cond, __LINE__)

void test_weapon_blood_persistence_against_rapid_fade() {
    // 1. Even 30 consecutive vigorous cast-off bursts (180 flung drops!) keep a rich battle coat (>= 0.26) on the weapon:
    float bladeAmt = 1.0f;
    for (int swing = 0; swing < 30; ++swing) {
        bladeAmt = fp::blood::drainWeaponAmount(bladeAmt, 0.01f, 6, true);
    }
    CHECK(bladeAmt >= fp::blood::castOffResidualFloor);
    CHECK(bladeAmt > 0.25f);

    // 2. Passive dripping over 10 minutes settles onto passiveResidualFloor (>= 0.38, ~62% sqrt stain visibility):
    float idleAmt = 1.0f;
    for (int drop = 0; drop < 600; ++drop) {
        idleAmt = fp::blood::drainWeaponAmount(idleAmt, 0.01f, 1, false);
    }
    CHECK(idleAmt >= fp::blood::passiveResidualFloor);
    CHECK(idleAmt < fp::blood::passiveResidualFloor + 0.02f);
}

void test_limb_radial_normal_prevents_wrist_and_ankle_clipping() {
    // Forearm whose joint origin is at the elbow {0,0,0} and whose bone runs 30 cm along +Y to the wrist:
    const float forearmTetra[4][3] = {
        { 0.f,  0.f,  0.f}, // elbow pivot
        { 0.f, 30.f,  0.f}, // wrist end (longest edge = +Y bone axis!)
        { 3.f, 12.f,  2.f},
        {-3.f, 12.f, -2.f},
    };
    // Hit near the wrist on the +Z skin surface: {0.4, 25.0, 4.2}
    // Previously `normalize(local)` pointed 80.5 deg along +Y ({0.016, 0.986, 0.166}), failing dot(n, nPart) against {0,0,1}!
    const float hitWrist[3] = {0.4f, 25.0f, 4.2f};
    float nrm[3]{}, along[3] = {1.f, 0.2f, 0.f};
    fp::blood::computeLimbRadialBasis(hitWrist, forearmTetra, nrm, along, 0.42f);

    const float nLen = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
    const float aLen = std::sqrt(along[0] * along[0] + along[1] * along[1] + along[2] * along[2]);
    const float dotNA = nrm[0] * along[0] + nrm[1] * along[1] + nrm[2] * along[2];
    CHECK(std::fabs(nLen - 1.f) < 1e-4f);
    CHECK(std::fabs(aLen - 1.f) < 1e-4f);
    CHECK(std::fabs(dotNA) < 1e-4f);
    // Outward normal points radially along +Z (> 0.95), NOT along the +Y bone!
    CHECK(nrm[2] > 0.95f);
    CHECK(std::fabs(nrm[1]) < 0.05f);
}

void test_door_prop_and_two_sided_blade_impact_bases() {
    // 1. 110 cm wide wooden door (hinge at x=0, struck near latch x=92, y=45, z=+2.5 from front +Z striker):
    const float toStrikerDoor[3] = {-55.f, 12.f, 78.f};
    const float negStrike[3] = {-0.7f, 0.f, 0.7f};
    float doorNrm[3]{}, doorAlong[3] = {0.95f, -0.31f, 0.0f};
    fp::blood::computeSurfaceImpactBasis(toStrikerDoor, negStrike, /*twoSidedBlade=*/false, doorNrm, doorAlong, 0.25f);
    // Front face of door has surface normal (0, 0, +1); back face has (0, 0, -1):
    CHECK(doorNrm[2] > 0.75f);  // front face strongly admitted (dot > +0.75 >> -0.18)!
    CHECK(-doorNrm[2] < -0.75f); // back face cleanly rejected (dot < -0.75 < -0.18)!

    // 2. Thin held sword blade (`twoSidedBlade = true`): normal is zero (`hasPartN == false`) so battle scratches
    // render on both bevels/flats as the player rotates their wrist in first person, with unit `along` preserved!
    float bladeNrm[3] = {1.f, 1.f, 1.f}, bladeAlong[3] = {0.f, 4.5f, 1.5f};
    fp::blood::computeSurfaceImpactBasis(toStrikerDoor, negStrike, /*twoSidedBlade=*/true, bladeNrm, bladeAlong, 0.61f);
    CHECK(bladeNrm[0] == 0.f && bladeNrm[1] == 0.f && bladeNrm[2] == 0.f);
    const float bLen = std::sqrt(bladeAlong[0] * bladeAlong[0] + bladeAlong[1] * bladeAlong[1] + bladeAlong[2] * bladeAlong[2]);
    CHECK(std::fabs(bLen - 1.f) < 1e-4f);
    CHECK(bladeAlong[1] > 0.90f);
}

void test_contact_pair_cooldown_deduplicates_substeps_without_blocking_other_props() {
    fp::blood::ImpactPairCooldown table[8]{};
    const uintptr_t sword = 0x1001u, door = 0x2002u, crate = 0x3003u, wall = 0x1u;

    // First substep of swing on door is accepted; next 5 physics substeps within 185 ms are debounced:
    CHECK(fp::blood::acceptSurfaceContactPair(table, sword, door, 1000ull, 185ull));
    CHECK(!fp::blood::acceptSurfaceContactPair(table, sword, door, 1016ull, 185ull));
    CHECK(!fp::blood::acceptSurfaceContactPair(table, sword, door, 1180ull, 185ull));

    // Cleaving through a crate and then scraping a stone wall on the very same swing both register immediately:
    CHECK(fp::blood::acceptSurfaceContactPair(table, sword, crate, 1032ull, 185ull));
    CHECK(fp::blood::acceptSurfaceContactPair(table, sword, wall, 1048ull, 210ull));

    // Second swing at the door 200 ms later registers a fresh chop:
    CHECK(fp::blood::acceptSurfaceContactPair(table, sword, door, 1205ull, 185ull));
    // Null weapon is safely rejected:
    CHECK(!fp::blood::acceptSurfaceContactPair(table, uintptr_t(0), door, 2000ull, 185ull));
}

void test_spatter_cap_never_evicts_real_wounds_or_prop_wall_marks() {
    // 30 close-up spatters on player's own first-person hands/sleeves (30-50 cm -> effectiveSq = 900..2500)
    // plus 25 real cuts on opponents, weapon scratches, door gashes, and stone wall gouges (1.5-6 m -> 22500..360000):
    std::vector<fp::blood::ShownWoundOrderItem> items;
    for (unsigned i = 0; i < 30; ++i) {
        items.push_back({900.f + float(i) * 50.f, i, /*isSpatter=*/true});
    }
    for (unsigned i = 0; i < 25; ++i) {
        items.push_back({22500.f + float(i) * 12000.f, 100u + i, /*isSpatter=*/false});
    }

    unsigned out[40]{};
    const unsigned picked = fp::blood::selectShownWoundIndices(items.data(), unsigned(items.size()), 40u, 12u, out);
    // 12 spatters + all 25 real cuts/prop/wall/weapon decals = 37 total shown!
    CHECK(picked == 37u);
    unsigned spatterCount = 0, realWoundCount = 0;
    for (unsigned k = 0; k < picked; ++k) {
        if (out[k] < 100u) ++spatterCount;
        else ++realWoundCount;
    }
    CHECK(spatterCount == 12u);
    CHECK(realWoundCount == 25u);
}

void test_tightened_wrist_and_hand_spatter_radii() {
    CHECK(std::fabs(fp::blood::spatterSphereRadiusForPart(16) - 4.5f) < 1e-4f); // right hand
    CHECK(std::fabs(fp::blood::spatterSphereRadiusForPart(3) - 4.5f) < 1e-4f);  // right foot
    CHECK(std::fabs(fp::blood::spatterSphereRadiusForPart(12) - 6.0f) < 1e-4f); // right forearm
    CHECK(std::fabs(fp::blood::spatterSphereRadiusForPart(2) - 6.0f) < 1e-4f);  // right shin
    CHECK(std::fabs(fp::blood::spatterSphereRadiusForPart(8) - 14.5f) < 1e-4f); // chest
}

void test_smart_wound_slot_replacement_protects_character_wounds() {
    fp::blood::WoundSlotMeta slots[8]{};
    // Slots 0..3: live character cuts (born 10..40)
    for (unsigned i = 0; i < 4; ++i) slots[i] = {10ull + i * 10ull, true, false, false};
    // Slots 4..5: prop/wall surface marks (oldest surface = slot 5 at born=15)
    slots[4] = {55ull, true, false, true};
    slots[5] = {15ull, true, false, true};
    // Slots 6..7: secondary spatters (oldest spatter = slot 7 at born=12; slot 6 empty first)
    slots[6] = {0ull, false, false, false};
    slots[7] = {12ull, true, true, false};

    unsigned ringNext = 0u; // points right at character wound #0!
    // 1. Empty slot (6) is chosen first without touching character wound #0 or advancing ringNext:
    CHECK(fp::blood::selectWoundReplacementSlot(slots, 8u, 0u, 8u, 8u, ringNext) == 6u);
    CHECK(ringNext == 0u);

    // 2. Once all slots are occupied, oldest spatter (7, born=12) is evicted before surface marks or character wounds:
    slots[6] = {90ull, true, true, false};
    CHECK(fp::blood::selectWoundReplacementSlot(slots, 8u, 1u, 8u, 2u, ringNext) == 7u);
    CHECK(ringNext == 0u);

    // 3. When no spatters remain, oldest prop/wall surface mark (5, born=15) is evicted instead of character wound #0:
    slots[6] = {80ull, true, false, false};
    slots[7] = {85ull, true, false, false};
    CHECK(fp::blood::selectWoundReplacementSlot(slots, 8u, 1u, 8u, 2u, ringNext) == 5u);
    CHECK(ringNext == 0u);

    // 4. Per-part cap reached (`onPart >= capOnPart`) replaces `oldestSamePart` directly:
    CHECK(fp::blood::selectWoundReplacementSlot(slots, 8u, 6u, 6u, 3u, ringNext) == 3u);

    // 5. All slots occupied by real character wounds below cap -> advances ringNext cleanly:
    slots[4].isSurfaceMark = false;
    slots[5].isSurfaceMark = false;
    CHECK(fp::blood::selectWoundReplacementSlot(slots, 8u, 1u, 8u, 2u, ringNext) == 0u);
    CHECK(ringNext == 1u);
}
} // namespace

int main() {
    test_weapon_blood_persistence_against_rapid_fade();
    test_limb_radial_normal_prevents_wrist_and_ankle_clipping();
    test_door_prop_and_two_sided_blade_impact_bases();
    test_contact_pair_cooldown_deduplicates_substeps_without_blocking_other_props();
    test_spatter_cap_never_evicts_real_wounds_or_prop_wall_marks();
    test_tightened_wrist_and_hand_spatter_radii();
    test_smart_wound_slot_replacement_protects_character_wounds();
    if (failures) return 1;
    std::puts("impact_and_overhead_tests passed");
    return 0;
}
