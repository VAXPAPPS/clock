#pragma once
/// @file clock_app.hpp
/// @brief VAXP Clock — ENKI C++20 Reactive Desktop Application Widget.

#include "core/clock_engine.hpp"
#include "enki/tree/widget.hpp"
#include "enki/state/state.hpp"

#include <memory>

namespace vclock {

class ClockApp : public enki::StatefulWidget {
public:
    std::shared_ptr<ClockStateStore> store;

    explicit ClockApp(std::shared_ptr<ClockStateStore> shared_store = nullptr)
        : StatefulWidget(enki::Key::string("vclock_root")),
          store(std::move(shared_store)) {}

    [[nodiscard]] std::unique_ptr<enki::State> createState() override;
    [[nodiscard]] std::string_view typeName() const override { return "ClockApp"; }
};

} // namespace vclock
