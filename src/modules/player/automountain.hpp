#pragma once

#include "../Module.hpp"
#include <bedrocktools/sdk/Types.hpp>
#include <cstdint>

// Look down: selects a hotbar block and places it against the face under the crosshair.
class AutoMountainModule : public Module {
public:
    AutoMountainModule();
    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

private:
    using StartBuildBlockFn = void (*)(void*, const void*, std::uint8_t, std::uint32_t);
    using GetHitResultFn = void* (*)(void*);
    using SwingFn = bool (*)(void*, std::uint8_t);

    void tick(void* player);
    bool selectBlockSlot(void* player);
    void reset();
    void restoreSlot(void* player);
    int* selectedSlot(void* player);

    StartBuildBlockFn m_buildGameMode = nullptr;
    StartBuildBlockFn m_buildSurvival = nullptr;
    GetHitResultFn m_getHitResult = nullptr;
    SwingFn m_swing = nullptr;

    void* m_player = nullptr;
    void* m_gameMode = nullptr;
    bool m_survival = false;

    bedrocktools::sdk::BlockPos m_last{};
    std::uint8_t m_lastFace = 0;
    bool m_hasLast = false;
    int m_wait = 0;
    float m_credit = 1.0f;

    int m_previousSlot = -1;   // slot to return to, -1 = none
    int m_blockSlot = -1;      // slot the mod switched to
    bool m_rapidSwitch = true;

    int m_cps = 14;
    int m_lookDownAngle = 80;
};
