#include "AppSettings.h"
#include "Core/Paths.h"

juce::File AppSettings::file()
{
    if (fileOverride != juce::File())
        return fileOverride;
    return dig::paths::appData().getChildFile ("Settings.xml");
}

AppSettings AppSettings::load()
{
    AppSettings s;
    const auto xml = juce::XmlDocument::parse (file());
    if (xml == nullptr || ! xml->hasTagName ("DIGSETTINGS"))
        return s;
    s.spaceBar = (SpaceBar) juce::jlimit (0, 2, xml->getIntAttribute ("spaceBar", 0));
    s.padEngine = (PadEngine) juce::jlimit (0, 1, xml->getIntAttribute ("padEngine", 0));
    s.samplesHintSeen = xml->getBoolAttribute ("samplesHintSeen", false);
    s.windowScale = nearestScaleStep ((float) xml->getDoubleAttribute ("windowScale", 1.0));   // U3: alte Werte (z. B. 0,85) → Stufe
    return s;
}

float AppSettings::nearestScaleStep (float scale) noexcept
{
    if (! std::isfinite (scale))
        return kScaleSteps.front();
    float best = kScaleSteps.front();
    for (const float step : kScaleSteps)
        if (std::abs (scale - step) < std::abs (scale - best) - 1.0e-4f)
            best = step;
    return best;
}

bool AppSettings::save() const
{
    juce::XmlElement xml ("DIGSETTINGS");
    xml.setAttribute ("spaceBar", (int) spaceBar);
    xml.setAttribute ("padEngine", (int) padEngine);
    xml.setAttribute ("samplesHintSeen", samplesHintSeen);
    xml.setAttribute ("windowScale", (double) windowScale);
    const auto f = file();
    return f.getParentDirectory().createDirectory() && xml.writeTo (f);
}
