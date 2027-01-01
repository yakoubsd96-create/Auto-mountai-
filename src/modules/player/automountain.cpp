#include "automountain.hpp"

#include "core/GameHooks.hpp"
#include <bedrocktools/events/EventBus.hpp>
#include <bedrocktools/memory/Signatures.hpp>
#include <bedrocktools/sdk/offsets/Inventory.hpp>
#include <bedrocktools/sdk/world/Actor.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace {
namespace sdk = bedrocktools::sdk;
namespace inv = bedrocktools::sdk::offsets::Inventory;

// Not part of the BedrockTools headers. Verify these first if the mod misbehaves.
constexpr std::size_t kSelectedSlot = 0x10;   // int in PlayerInventory
constexpr std::size_t kStackBlock = 0x18;     // Block* in ItemStack
constexpr std::size_t kHitFace = 28;          // uint8 in HitResult
constexpr std::size_t kHitBlock = 32;         // BlockPos in HitResult
constexpr int kHitTile = 0;
constexpr std::uint8_t kFaceUp = 1;
constexpr std::uint8_t kSwingSourceBuild = 1;
constexpr int kHotbarSize = 9;

template <class T>
T& at(void* object, std::size_t offset) {
    return *reinterpret_cast<T*>(static_cast<std::byte*>(object) + offset);
}
}

AutoMountainModule::AutoMountainModule()
    : Module("Auto Mountain", "Build only on the block directly below while looking down; block breaking is disabled while active.") {}

void AutoMountainModule::onInit() {
    using bedrocktools::memory::SignatureId;
    using bedrocktools::memory::resolve;
    m_buildGameMode = reinterpret_cast<StartBuildBlockFn>(resolve(SignatureId::GameModeStartBuildBlock));
    m_buildSurvival = reinterpret_cast<StartBuildBlockFn>(resolve(SignatureId::SurvivalModeStartBuildBlock));
    m_getHitResult = reinterpret_cast<GetHitResultFn>(resolve(SignatureId::LevelGetHitResult));
    m_swing = reinterpret_cast<SwingFn>(resolve(SignatureId::LocalPlayerSwing));

    auto& bus = bedrocktools::events::bus();
    // The GameMode pointer is learned from the player's own block actions.
    bus.subscribe<bedrocktools::events::GameModeActionEvent>([this](auto& event) {
        using bedrocktools::events::GameModeAction;
        if (event.action != GameModeAction::StartBuildBlock && event.action != GameModeAction::UseItemOn &&
            event.action != GameModeAction::StartDestroyBlock) return;
        m_gameMode = event.gameMode;
        m_survival = event.modeKind == bedrocktools::events::GameModeType::SurvivalMode;
    });
    bus.subscribe<bedrocktools::events::LocalPlayerTickEvent>([this](auto& event) {
        tick(event.player);
    });
}

void AutoMountainModule::onEnable() {
    bedrocktools::core::gamehooks::setBlockBreakingBlocked(true);
}

void AutoMountainModule::onDisable() {
    bedrocktools::core::gamehooks::setBlockBreakingBlocked(false);
    reset();
}

void AutoMountainModule::reset() {
    m_hasLast = false;
    m_credit = 1.0f;
    m_wait = 0;
}

int* AutoMountainModule::selectedSlot(void* player) {
    void* proxy = at<void*>(player, inv::PlayerInventory);
    if (!proxy) return nullptr;
    int& selected = at<int>(proxy, kSelectedSlot);
    return selected >= 0 && selected < kHotbarSize ? &selected : nullptr;
}

void AutoMountainModule::restoreSlot(void* player) {
    if (m_previousSlot < 0) return;
    int* selected = selectedSlot(player);
    // If you changed the slot yourself in the meantime, leave your choice alone.
    if (selected && *selected == m_blockSlot) *selected = m_previousSlot;
    m_previousSlot = -1;
    m_blockSlot = -1;
}

bool AutoMountainModule::selectBlockSlot(void* player) {
    void* proxy = at<void*>(player, inv::PlayerInventory);
    if (!proxy) return false;
    void* container = at<void*>(proxy, inv::PlayerInventoryContainer);
    if (!container) return false;
    auto* begin = at<std::byte*>(container, inv::FillingContainerItems);
    auto* end = at<std::byte*>(container, inv::FillingContainerItems + sizeof(void*));
    if (!begin || end < begin + kHotbarSize * inv::ItemStackSize) return false;

    int& selected = at<int>(proxy, kSelectedSlot);
    if (selected < 0 || selected >= kHotbarSize) return false;   // offset is wrong: do not write

    auto hasBlock = [&](int slot) {
        void* stack = begin + slot * inv::ItemStackSize;
        return at<std::uint8_t>(stack, inv::ItemStackValid) != 0 &&
               at<std::uint8_t>(stack, inv::ItemStackCount) != 0 &&
               at<void*>(stack, kStackBlock) != nullptr;
    };
    if (hasBlock(selected)) return true;
    for (int slot = 0; slot < kHotbarSize; ++slot) {
        if (hasBlock(slot)) {
            if (m_previousSlot < 0 || selected != m_blockSlot) m_previousSlot = selected;
            m_blockSlot = slot;
            selected = slot;
            return true;
        }
    }
    return false;
}

void AutoMountainModule::tick(void* rawPlayer) {
    auto* player = static_cast<sdk::Player*>(rawPlayer);
    if (rawPlayer != m_player) {   // new world or respawn: old pointers are unsafe
        m_player = rawPlayer;
        m_gameMode = nullptr;
        m_previousSlot = -1;
        m_blockSlot = -1;
        reset();
    }
    if (!player) return;
    if (!enabled) {
        restoreSlot(rawPlayer);
        return;
    }
    if (!m_gameMode || !m_getHitResult) return;
    const auto build = m_survival ? m_buildSurvival : m_buildGameMode;
    if (!build) return;

    // Positive pitch means looking down.
    if (player->rotation().x < static_cast<float>(m_lookDownAngle)) {
        restoreSlot(rawPlayer);
        reset();
        return;
    }

    auto* level = player->level();
    void* hit = level ? m_getHitResult(level) : nullptr;
    if (!hit || at<int>(hit, sdk::offsets::HitResult::mType) != kHitTile) {
        restoreSlot(rawPlayer);
        return;
    }
    const auto face = at<std::uint8_t>(hit, kHitFace);
    if (face != kFaceUp) {
        restoreSlot(rawPlayer);
        return;
    }
    const auto block = at<sdk::BlockPos>(hit, kHitBlock);
    const auto position = player->position();
    if (block.x != static_cast<int>(std::floor(position.x)) ||
        block.z != static_cast<int>(std::floor(position.z)) ||
        block.y >= static_cast<int>(std::floor(position.y))) {
        restoreSlot(rawPlayer);
        return;
    }

    // Only switch slots after the crosshair confirms the block directly beneath the player.
    const bool hasBlockInHand = selectBlockSlot(rawPlayer);
    if (!m_rapidSwitch) m_previousSlot = -1;

    // 20 ticks per second, at most one placement per tick.
    m_credit = std::min(m_credit + static_cast<float>(m_cps) / 20.0f, 2.0f);
    if (m_wait > 0) --m_wait;
    if (m_credit < 1.0f) return;

    // The crosshair may not have updated yet: do not click the same face twice in a row.
    if (m_hasLast && m_wait > 0 && face == m_lastFace &&
        block.x == m_last.x && block.y == m_last.y && block.z == m_last.z) return;

    if (!hasBlockInHand) return;
    m_credit -= 1.0f;
    m_last = block;
    m_lastFace = face;
    m_hasLast = true;
    m_wait = 4;
    if (!m_swing) {
        m_swing = reinterpret_cast<SwingFn>(
            bedrocktools::memory::resolve(bedrocktools::memory::SignatureId::LocalPlayerSwing));
    }
    if (m_swing) m_swing(rawPlayer, kSwingSourceBuild);
    build(m_gameMode, &block, face, 0);
}

void AutoMountainModule::loadConfig(const nlohmann::json& j) {
    if (j.contains("m_cps")) m_cps = std::clamp(j["m_cps"].get<int>(), 1, 14);
    if (j.contains("m_lookDownAngle")) m_lookDownAngle = std::clamp(j["m_lookDownAngle"].get<int>(), 80, 89);
    if (j.contains("m_rapidSwitch")) m_rapidSwitch = j["m_rapidSwitch"].get<bool>();
    Module::loadConfig(j);
}

void AutoMountainModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["m_cps"] = m_cps;
    j["m_rapidSwitch"] = m_rapidSwitch;
    j["m_lookDownAngle"] = m_lookDownAngle;
}
