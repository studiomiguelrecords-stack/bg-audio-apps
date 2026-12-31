#include "SlotParameter.h"

namespace bgvl
{
namespace
{
    juce::NormalisableRange<float> makeRange (const ParamSpec& spec)
    {
        return { spec.min, spec.max,
                 [spec] (float, float, float n) { return spec.fromNormalised (n); },
                 [spec] (float, float, float v) { return spec.toNormalised (v); },
                 [spec] (float, float, float v) { return spec.clamp (v); } };
    }

    /// Number or label without a unit.
    juce::String plainText (const ParamSpec& spec, float v)
    {
        if (spec.kind == ParamSpec::Kind::toggle) return v >= 0.5f ? "On" : "Off";
        if (spec.kind == ParamSpec::Kind::choice) return spec.choices[static_cast<std::size_t> (spec.clamp (v))];
        if (! spec.minLabel.empty() && v <= spec.min) return spec.minLabel;
        const juce::String text = spec.decimals > 0 ? juce::String (v, spec.decimals) : juce::String (juce::roundToInt (v));
        return text.trimCharactersAtStart ("-0.").isEmpty() ? text.trimCharactersAtStart ("-") : text; // No "-0.0".
    }
} // namespace

SlotParameter::SlotParameter (std::atomic<float>& engineValue, ParamSpec paramSpec,
                              const juce::String& permanentId, const juce::String& hostName)
    : RangedAudioParameter (juce::ParameterID { permanentId, 1 }, hostName,
                            juce::AudioProcessorParameterWithIDAttributes().withLabel (paramSpec.unit)),
      target (engineValue), details (std::move (paramSpec)), range (makeRange (details))
{
}

void SlotParameter::setNatural (float value)
{
    value = details.clamp (value);
    if (target.exchange (value, std::memory_order_relaxed) != value)
        sendValueChangedMessageToListeners (getValue());
}

juce::String SlotParameter::describe (const ParamSpec& spec, float v)
{
    const bool isLabel = spec.kind != ParamSpec::Kind::continuous || (! spec.minLabel.empty() && v <= spec.min);
    if (isLabel || spec.unit.empty()) return plainText (spec, v);
    if (spec.unit == "Hz" && v >= 1000.0f) return juce::String (v * 0.001f, v < 10000.0f ? 2 : 1) + " kHz";
    return plainText (spec, v) + (spec.unit == "%" ? "" : " ") + spec.unit;
}

float SlotParameter::getValue() const                  { return details.toNormalised (natural()); }
void  SlotParameter::setValue (float normalised)       { target.store (details.fromNormalised (normalised), std::memory_order_relaxed); }
float SlotParameter::getDefaultValue() const           { return details.toNormalised (details.def); }
bool  SlotParameter::isDiscrete() const                { return details.kind != ParamSpec::Kind::continuous; }
bool  SlotParameter::isBoolean() const                 { return details.kind == ParamSpec::Kind::toggle; }

int SlotParameter::getNumSteps() const
{
    return isDiscrete() ? juce::roundToInt (details.max - details.min) + 1 : juce::AudioProcessor::getDefaultNumParameterSteps();
}

juce::String SlotParameter::getText (float normalised, int maximumLength) const
{
    const auto text = plainText (details, details.fromNormalised (normalised));
    return maximumLength > 0 ? text.substring (0, maximumLength) : text;
}

float SlotParameter::getValueForText (const juce::String& text) const
{
    const auto t = text.trim().toLowerCase();

    if (details.kind == ParamSpec::Kind::toggle)
        return t == "on" || t == "yes" || t == "true" || t.getFloatValue() >= 0.5f ? 1.0f : 0.0f;

    if (details.kind == ParamSpec::Kind::choice)
        for (std::size_t i = 0; i < details.choices.size(); ++i)
            if (t == juce::String (details.choices[i]).toLowerCase())
                return details.toNormalised (static_cast<float> (i));

    if (! details.minLabel.empty() && t == juce::String (details.minLabel).toLowerCase()) return 0.0f;
    if (! t.containsAnyOf ("0123456789")) return getValue(); // Not a number: leave the value alone.

    // "1.2k", "1,2 kHz" and "1200" all mean the same thing.
    const float number = t.replaceCharacter (',', '.').getFloatValue();
    return details.toNormalised (t.containsChar ('k') ? number * 1000.0f : number);
}

} // namespace bgvl
