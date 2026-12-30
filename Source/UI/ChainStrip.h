#pragma once

#include "../Plugin/PluginProcessor.h"
#include "Controls.h"
#include "PluginPicker.h"

namespace bgvl::ui
{

/// The routing. On top the main lane as a row of tiles, in processing order
/// from left to right. Below it one row per parallel lane, wired to the place
/// on the main lane it starts from.
///
/// Drag to reorder or to move a module to another lane, click to open, "+" to
/// add, "x" to remove.
class ChainStrip final : public juce::Component
{
public:
    explicit ChainStrip (PluginProcessor& processor);
    ~ChainStrip() override;

    std::function<void (int slot)> onSelect;

    /// The user picked one of their own plugins, or wants to look for a file
    /// (empty path), for the given lane (-1: the main one).
    std::function<void (const juce::String& path, int lane)> onAddPlugin;

    void setSelected (int slot);

    static constexpr int kMainHeight = 100, kLaneHeight = 38, kGutter = 14, kFooter = 26, kFullFooter = 6;

    /// Grows with every parallel lane.
    int neededHeight() const;
    std::function<void()> onHeightChanged;

    /// Rebuilds the tiles when the routing in the engine is not the one shown.
    void syncWithEngine();

    /// Call once per frame and module.
    void update (int slot, float reductionDb, double frameSeconds);

    void paint (juce::Graphics&) override;
    void resized() override;

    /// Slots as shown on screen, left to right. -1: the main lane.
    std::vector<int> shownOrder (int lane = -1) const;

private:
    class Tile;
    class LaneRow;
    using Tiles = std::vector<std::unique_ptr<Tile>>;

    void drag (Tile&, juce::Point<int> centre);
    void drop();
    void remove (int slot);
    void showAddMenu (int lane, juce::Component& button);
    void showLaneMenu();
    void placeTiles (bool animated);
    juce::Rectangle<int> boundsForPosition (int lane, int position) const;
    juce::Rectangle<int> rowFor (int lane) const; ///< Where the tiles of a lane go. Empty while it is not in use.
    int  pitch (int lane) const; ///< From one tile to the next. Shrinks when the chain gets long.
    bool hasRoom() const;
    Tiles& on (int lane)             { return tiles[(std::size_t) (lane + 1)]; }
    const Tiles& on (int lane) const { return tiles[(std::size_t) (lane + 1)]; }

    PluginProcessor& processor;
    std::array<Tiles, 1 + ModulePool::kLanes> tiles; ///< The main lane first.
    std::array<std::unique_ptr<LaneRow>, ModulePool::kLanes> rows;
    Routing shown;
    Tile* held = nullptr;
    int selected = -1;
    juce::TextButton addButton { "+" }, newLane { "+ Parallel lane" };
    PluginPicker picker;
};

} // namespace bgvl::ui
