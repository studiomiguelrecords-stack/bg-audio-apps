#pragma once

#include "../Modules/Module.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace bgvl
{

/// Shows one engine value to the host as an automatable parameter.
///
/// The engine holds the only copy, in natural units. The host sees the same
/// value normalised. Nothing is cached, so the two can never disagree.
class SlotParameter final : public juce::RangedAudioParameter
{
public:
    SlotParameter (std::atomic<float>& engineValue, ParamSpec paramSpec,
                   const juce::String& permanentId, const juce::String& hostName);

    const ParamSpec& spec() const noexcept { return details; }
    float natural() const noexcept         { return target.load (std::memory_order_relaxed); }

    /// Sets a natural value. Host and interface are told only if it changed.
    void setNatural (float value);

    /// The value as the interface shows it: "-18.0 dB", "1.25 kHz", "Off".
    static juce::String describe (const ParamSpec& spec, float natural);

    float getValue() const override;
    void  setValue (float normalised) override;
    float getDefaultValue() const override;
    int   getNumSteps() const override;
    bool  isDiscrete() const override;
    bool  isBoolean() const override;
    juce::String getText (float normalised, int maximumLength) const override;
    float getValueForText (const juce::String& text) const override;
    const juce::NormalisableRange<float>& getNormalisableRange() const override { return range; }

private:
    std::atomic<float>& target;
    const ParamSpec details;
    const juce::NormalisableRange<float> range;
};

} // namespace bgvl
