#pragma once

#include <JuceHeader.h>
#include "Plugin/PluginProcessor.h"

#include <array>

// Einrichtung: was Crate Cat zum Graben braucht – Discogs-Token (im Programm speichern + prüfen), yt-dlp, ffmpeg,
// Stem-Engine. Öffnet über ⚙ → Setup oder von selbst, wenn NEXT RECORD noch nicht graben kann. Deckt das Fenster ab wie das Filter-Sheet.
class SetupSheet final : public juce::Component, private juce::Timer
{
public:
    SetupSheet (dig::setup::TokenChecker&, dig::install::Installer&);
    void open();                       // sucht Werkzeuge neu, prüft einen gespeicherten Token
    void close();
    std::function<void()> onClose;     // Done / Esc

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    // Anzeige-Zeilen (auch für Tests)
    juce::String getTokenLine() const;
    juce::String getToolLine (int tool) const;   // 0 yt-dlp · 1 ffmpeg · 2 Stem-Engine
    static juce::String getToolNeed (int tool);   // „required“ / „optional“ (ffmpeg: required, wo Crate Cat umwandelt – B2 a)
    static juce::String getToolWhat (int tool);   // Erklärung unter dem Namen
    bool isTokenOk() const;
    juce::TextEditor& getTokenField() noexcept { return tokenField; }
    juce::TextButton& getSaveButton() noexcept { return saveButton; }
    juce::TextButton& getLinkButton() noexcept { return linkButton; }
    juce::TextButton& getDoneButton() noexcept { return doneButton; }
    juce::TextButton& getInstallButton (int tool) noexcept { return installButtons[(size_t) (tool == 0 ? 0 : 1)]; }   // 0 yt-dlp · 2 Stems
    void setBuildInfo (const juce::String& s) { buildInfo = s; repaint(); }   // Version · Build-Zeit · Host
    const juce::String& getBuildInfo() const noexcept { return buildInfo; }
    void poll() { timerCallback(); }   // Stand von Token-Prüfung + Download übernehmen (Timer; Tests)
    static constexpr const char* kTokenPage = "https://www.discogs.com/settings/developers";

private:
    void timerCallback() override;
    void save();
    void rescanTools();
    void updateInstallButtons();
    void install (int tool);
    struct Areas
    {
        juce::Rectangle<int> panel, header, token, tokenField, tokenStatus, tools[3], footer;
    };
    Areas areas() const;

    dig::setup::TokenChecker& checker;
    dig::install::Installer& installer;
    dig::install::State shownInstall;
    std::array<juce::TextButton, 2> installButtons;   // yt-dlp · Stem-Engine
    juce::TextEditor tokenField;
    juce::TextButton saveButton, linkButton, doneButton;
    juce::String saveProblem;            // „zu kurz“ / „nicht speicherbar“ (bis zur nächsten Eingabe)
    bool hasToken = false;
    dig::setup::TokenCheck shownCheck;
    std::array<dig::setup::Tool, 2> tools;
    bool stemsInstalled = false;
    juce::String buildInfo;
};
