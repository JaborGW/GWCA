// Skill templates: decoding a template code (ported from the original GWCA) and loading one onto the player or a hero
// through the client's change-profession, load-attributes and load-skills functions.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <cstring>

using ConstAttribute = GW::Constants::Attribute;
using ConstProfession = GW::Constants::Profession;

namespace {
    using GW::SkillbarMgr::SkillTemplate;
    using GWCAOpen::Step;

    // The three loaders are called in TemplatesHelpers.cpp right after its "targetPrimaryProf ==
    // templateData.profPrimary" assertion, recognised by what they're passed (template = ebx today, edi in 2024):
    // `push [template+4]; push agent; call ChangeSecondary`, `push [template+8]; push agent; call LoadAttributes`,
    // `push 8; push agent; call LoadSkills`.
    uintptr_t CallAfter(const uintptr_t assertion, const char* pattern, const char* mask, const int call_offset)
    {
        const auto at = GW::Scanner::FindInRange(pattern, mask, call_offset, assertion + 15, assertion + 0x80);
        return at ? GW::Scanner::FunctionFromNearCall(at, true) : 0;
    }
    uintptr_t ChangeSecondaryCall(const uintptr_t a) { return CallAfter(a, "\xFF\x00\x04\x00\xE8", "x?x?x", 4); }
    uintptr_t LoadAttributesCall(const uintptr_t a) { return CallAfter(a, "\xFF\x00\x08\x00\xE8", "x?x?x", 4); }
    uintptr_t LoadSkillsCall(const uintptr_t a) { return CallAfter(a, "\x6A\x08\x00\xE8", "xx?x", 3); }
    constexpr GWCAOpen::Anchor templates_assertion = {.pattern = "TemplatesHelpers.cpp", .message = "targetPrimaryProf == templateData.profPrimary"};
    GWCA_LOOKUP_REFINED(ChangeSecondaryFunction, Function, ChangeSecondaryCall, templates_assertion);
    GWCA_LOOKUP_REFINED(LoadAttributesFunction, Function, LoadAttributesCall, templates_assertion);
    GWCA_LOOKUP_REFINED(LoadSkillsFunction, Function, LoadSkillsCall, templates_assertion);

    using ChangeSecondary_pt = void(__cdecl*)(uint32_t agent_id, uint32_t profession);
    using LoadAttributes_pt = void(__cdecl*)(uint32_t agent_id, uint32_t count, uint32_t* ids, uint32_t* values);
    using LoadSkills_pt = void(__cdecl*)(uint32_t agent_id, uint32_t count, uint32_t* skill_ids);

    // Which profession an attribute belongs to, and whether it is that profession's primary attribute. Game constants
    // since Nightfall (the client's attribute table has no unambiguous anchor); PvE title attributes have none.
    struct AttributeInfo {
        ConstProfession profession;
        bool primary;
    };
    AttributeInfo AttributeOf(const ConstAttribute attribute)
    {
        using enum ConstAttribute;
        switch (attribute) {
            case FastCasting: return {ConstProfession::Mesmer, true};
            case IllusionMagic: case DominationMagic: case InspirationMagic: return {ConstProfession::Mesmer, false};
            case SoulReaping: return {ConstProfession::Necromancer, true};
            case BloodMagic: case DeathMagic: case Curses: return {ConstProfession::Necromancer, false};
            case EnergyStorage: return {ConstProfession::Elementalist, true};
            case AirMagic: case EarthMagic: case FireMagic: case WaterMagic: return {ConstProfession::Elementalist, false};
            case DivineFavor: return {ConstProfession::Monk, true};
            case HealingPrayers: case SmitingPrayers: case ProtectionPrayers: return {ConstProfession::Monk, false};
            case Strength: return {ConstProfession::Warrior, true};
            case AxeMastery: case HammerMastery: case Swordsmanship: case Tactics: return {ConstProfession::Warrior, false};
            case Expertise: return {ConstProfession::Ranger, true};
            case BeastMastery: case WildernessSurvival: case Marksmanship: return {ConstProfession::Ranger, false};
            case CriticalStrikes: return {ConstProfession::Assassin, true};
            case DaggerMastery: case DeadlyArts: case ShadowArts: return {ConstProfession::Assassin, false};
            case SpawningPower: return {ConstProfession::Ritualist, true};
            case Communing: case RestorationMagic: case ChannelingMagic: return {ConstProfession::Ritualist, false};
            case Leadership: return {ConstProfession::Paragon, true};
            case SpearMastery: case Command: case Motivation: return {ConstProfession::Paragon, false};
            case Mysticism: return {ConstProfession::Dervish, true};
            case ScytheMastery: case WindPrayers: case EarthPrayers: return {ConstProfession::Dervish, false};
            default: return {ConstProfession::None, false};
        }
    }

    constexpr uint32_t attribute_count = 45; // the profession attributes; ids 26-28 are unused

    ConstProfession SkillProfession(const GW::Constants::SkillID skill)
    {
        const auto data = GW::SkillbarMgr::GetSkillConstantData(skill);
        return data ? static_cast<ConstProfession>(data->profession) : ConstProfession::None;
    }

    bool IsPrimaryAttributeRequired(const SkillTemplate& t, const ConstProfession profession)
    {
        for (uint32_t i = 0; profession != ConstProfession::None && i < t.attributes_count; ++i) {
            const auto info = AttributeOf(t.attribute_ids[i]);
            if (info.profession == profession && info.primary) return true;
        }
        return false;
    }

    bool IsProfessionRequired(const SkillTemplate& t, const ConstProfession profession)
    {
        if (profession == ConstProfession::None) return false;
        for (const auto skill : t.skills) {
            if (SkillProfession(skill) == profession) return true;
        }
        for (uint32_t i = 0; i < t.attributes_count; ++i) {
            if (AttributeOf(t.attribute_ids[i]).profession == profession) return true;
        }
        return false;
    }

    const GW::ProfessionState* ProfessionStateOf(const uint32_t agent_id)
    {
        const auto world = GW::GetWorldContext();
        if (!world) return nullptr;
        for (const auto& state : world->party_profession_states) {
            if (state.agent_id == agent_id) return &state;
        }
        return nullptr;
    }

    // Template codes are base64, read as a little-endian bit stream: six bits per character, low bit first.
    struct BitReader {
        const char* text;
        size_t length;
        size_t bit = 0;

        static int Value(const char c)
        {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+') return 62;
            if (c == '/') return 63;
            return -1;
        }
        bool Valid() const
        {
            for (size_t i = 0; i < length; ++i) if (Value(text[i]) < 0) return false;
            return true;
        }
        size_t Remaining() const { return length * 6 - bit; }
        uint32_t Read(const int count)
        {
            uint32_t value = 0;
            for (int i = 0; i < count && bit < length * 6; ++i, ++bit) {
                value |= static_cast<uint32_t>((Value(text[bit / 6]) >> (bit % 6)) & 1) << i;
            }
            return value;
        }
    };

    struct SkillLoad {
        uint32_t agent_id;
        uint32_t skill_ids[8];
    };

    // The client sends its "skillbar updated" UI message without waiting for the server, so the load is queued onto
    // the game thread (as the original GWCA did) rather than run from wherever we were called.
    void __cdecl LoadSkillsOnGameThread(void* context)
    {
        const auto load = static_cast<SkillLoad*>(context);
        if (const auto load_skills = reinterpret_cast<LoadSkills_pt>(LoadSkillsFunction.Resolve())) {
            load_skills(load->agent_id, 8, load->skill_ids);
        }
        delete load;
    }
}

namespace GW::SkillbarMgr {
    extern "C" bool __cdecl GW_SkillbarMgr_DecodeSkillTemplate(SkillTemplate& result, const char* temp) noexcept
    {
        if (!temp) return false;
        BitReader bits{temp, strlen(temp)};
        if (!bits.length || bits.length * 6 >= 1024 || !bits.Valid()) return false;

        const auto header = bits.Read(4);
        if (header != 0 && header != 14) return false;
        if (header == 14) bits.Read(4); // version
        const int bits_per_profession = 2 * static_cast<int>(bits.Read(2)) + 4;
        const auto primary = bits.Read(bits_per_profession);
        const auto secondary = bits.Read(bits_per_profession);
        if (primary == 0 || primary > 10 || secondary > 10) return false;

        const auto attributes = bits.Read(4);
        if (attributes >= 12) return false;
        const int bits_per_attribute = static_cast<int>(bits.Read(4)) + 4;
        result.attributes_count = 0;
        for (uint32_t i = 0; i < attributes; ++i) {
            const auto id = bits.Read(bits_per_attribute);
            const auto value = bits.Read(4);
            if (id >= attribute_count || value > 12) return false;
            if (!value) continue;
            const auto info = AttributeOf(static_cast<ConstAttribute>(id));
            if (static_cast<uint32_t>(info.profession) != primary && static_cast<uint32_t>(info.profession) != secondary) return false;
            if (info.primary && static_cast<uint32_t>(info.profession) != primary) return false;
            result.attribute_ids[result.attributes_count] = static_cast<ConstAttribute>(id);
            result.attribute_values[result.attributes_count] = value;
            ++result.attributes_count;
        }
        for (uint32_t i = result.attributes_count; i < 12; ++i) {
            result.attribute_ids[i] = ConstAttribute::None;
            result.attribute_values[i] = 0;
        }

        const int bits_per_skill = static_cast<int>(bits.Read(4)) + 8;
        size_t skills = 0;
        for (; skills < 8 && bits.Remaining() >= static_cast<size_t>(bits_per_skill); ++skills) { // the client accepts codes that omit trailing empty slots
            const auto id = static_cast<Constants::SkillID>(bits.Read(bits_per_skill));
            const auto data = GW::SkillbarMgr::GetSkillConstantData(id);
            if (!data || static_cast<uint32_t>(data->skill_id) != static_cast<uint32_t>(id)) return false;
            const auto profession = static_cast<uint32_t>(data->profession);
            if (profession != 0 && profession != primary && profession != secondary) return false;
            result.skills[skills] = id;
        }
        for (; skills < 8; ++skills) result.skills[skills] = Constants::SkillID::No_Skill;

        result.primary = static_cast<ConstProfession>(primary);
        result.secondary = static_cast<ConstProfession>(secondary);
        return true;
    }

    // As the original GWCA: outposts only; a primary that doesn't match is fine if the build only needs it as a
    // secondary (it is then loaded as the secondary); the secondary is changed if the build needs it and it's unlocked.
    extern "C" bool __cdecl GW_SkillbarMgr_LoadSkillTemplate(uint32_t agent_id, SkillTemplate& t) noexcept
    {
        const auto change_secondary = reinterpret_cast<ChangeSecondary_pt>(ChangeSecondaryFunction.Resolve());
        const auto load_attributes = reinterpret_cast<LoadAttributes_pt>(LoadAttributesFunction.Resolve());
        if (!change_secondary || !load_attributes || !LoadSkillsFunction.Resolve() ||
            GW::Map::GetInstanceType() != Constants::InstanceType::Outpost) {
            return false;
        }
        const auto player = GW::Agents::GetControlledCharacterId();
        if (!agent_id) agent_id = player;
        const auto state = ProfessionStateOf(agent_id);
        if (!agent_id || !state) return false;

        auto secondary = t.secondary;
        if (t.primary != ConstProfession::None && state->primary != t.primary) {
            if (IsPrimaryAttributeRequired(t, t.primary)) return false;
            if (IsProfessionRequired(t, t.primary)) {
                if (IsProfessionRequired(t, t.secondary)) return false;
                secondary = t.primary;
            }
        }
        if (secondary != ConstProfession::None && IsProfessionRequired(t, secondary)) {
            // Heroes have every secondary profession unlocked.
            if (agent_id == player && !state->IsProfessionUnlocked(secondary)) return false;
            if (state->secondary != secondary) change_secondary(agent_id, static_cast<uint32_t>(secondary));
        }

        auto load = new SkillLoad{agent_id, {}};
        for (int i = 0; i < 8; ++i) load->skill_ids[i] = static_cast<uint32_t>(t.skills[i]);
        GW::GameThread::Enqueue(LoadSkillsOnGameThread, load, 1);

        uint32_t ids[12];
        uint32_t values[12];
        uint32_t count = 0;
        for (; count < t.attributes_count && count < 12 && t.attribute_ids[count] != ConstAttribute::None; ++count) {
            ids[count] = static_cast<uint32_t>(t.attribute_ids[count]);
            values[count] = t.attribute_values[count];
        }
        load_attributes(agent_id, count, ids, values);
        return true;
    }
}
