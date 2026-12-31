#include "Plugin/Ui/SetupSheet.h"
#include "Plugin/Theme.h"
#include "Plugin/Ui/Controls.h"   // dig::web

// Einrichtung: Discogs-Token im Programm statt im Terminal, Zustand von yt-dlp / ffmpeg / Stem-Engine
namespace
{
    namespace ds = dig::setup;
    using dig::theme::text;

    void printText (juce::Graphics& g, const juce::String& s, juce::Rectangle<int> r, float size, juce::Colour c,
                    juce::Justification just = juce::Justification::centredLeft)
    {
        g.setColour (c);
        g.setFont (dig::theme::label (size));
        g.drawFittedText (s.toUpperCase(), r, just, 1, 0.8f);
    }

    void printBody (juce::Graphics& g, const juce::String& s, juce::Rectangle<int> r)
    {
        g.setColour (dig::theme::print2);
        g.setFont (dig::theme::font (12.5f));
        g.drawFittedText (s, r, juce::Justification::topLeft, 3, 1.0f);
    }

    void styleKey (juce::Button& b)
    {
        b.setWantsKeyboardFocus (false);
        b.setMouseClickGrabsKeyboardFocus (false);
    }

    struct ToolText
    {
        const char* name;
        const char* need;     // REQUIRED / OPTIONAL
        const char* what;
        const char* missing;  // Hinweis, solange es keinen Download-Knopf gibt
    };
    const ToolText toolTexts[3] {
        { "yt-dlp", "required", "Downloads the record's audio from YouTube.", "press INSTALL" },
        // ohne M4A-Leser (Windows) wandelt ffmpeg jeden Download um – dort Pflicht, kommt mit dem Installer
        dig::fetch::kConvertDownloads
            ? ToolText { "ffmpeg", "required", "Converts the downloaded audio into a format Crate Cat can open on this system.",
                         "included with the Crate Cat installer – run it again" }
            : ToolText { "ffmpeg", "optional", "Repairs the few downloads that arrive in an odd format.", "Terminal: brew install ffmpeg" },
        { "Stem engine", "optional", "Splits a record into VOX / DRUMS / BASS / MUSIC. Without it the mixer stays off.",
          "press INSTALL" },
    };
    bool isRequired (int tool) { return juce::String (toolTexts[tool].need) == "required"; }
    namespace di = dig::install;
    di::Part partOf (int tool) { return tool == 0 ? di::Part::ytDlp : di::Part::stemEngine; }
}

SetupSheet::SetupSheet (dig::setup::TokenChecker& tokenChecker, dig::install::Installer& inst)
    : checker (tokenChecker), installer (inst)
{
    // INSTALL / UPDATE / CANCEL je Werkzeug (yt-dlp, Stem-Engine); ffmpeg bleibt beim Terminal-Hinweis
    for (int k = 0; k < 2; ++k)
    {
        auto& b = installButtons[(size_t) k];
        const int tool = k == 0 ? 0 : 2;
        b.onClick = [this, tool] { install (tool); };
        styleKey (b);
        addChildComponent (b);
    }
    setWantsKeyboardFocus (true);

    tokenField.setPasswordCharacter ((juce::juce_wchar) 0x2022);
    tokenField.setTextToShowWhenEmpty (text ("Paste your Discogs token here"), dig::theme::print2);
    tokenField.setTooltip (text ("Your personal Discogs token – stays on this computer, only ever sent to Discogs. Enter = save"));
    tokenField.setFont (dig::theme::font (14.0f));
    tokenField.setColour (juce::TextEditor::backgroundColourId, dig::theme::key);
    tokenField.setColour (juce::TextEditor::textColourId, dig::theme::print);
    tokenField.setColour (juce::TextEditor::outlineColourId, dig::theme::hair);
    tokenField.setColour (juce::TextEditor::focusedOutlineColourId, dig::theme::signalColour);
    tokenField.setColour (juce::CaretComponent::caretColourId, dig::theme::signalColour);
    tokenField.setSelectAllWhenFocused (true);
    tokenField.setJustification (juce::Justification::centredLeft);
    tokenField.setIndents (10, 0);
    tokenField.onReturnKey = [this] { save(); };
    tokenField.onEscapeKey = [this] { close(); if (onClose) onClose(); };
    tokenField.onTextChange = [this] { if (saveProblem.isNotEmpty()) { saveProblem.clear(); repaint(); } };
    addAndMakeVisible (tokenField);

    saveButton.setButtonText ("SAVE");
    saveButton.setTooltip (text ("Save the token and check it with Discogs"));
    saveButton.onClick = [this] { save(); };
    styleKey (saveButton);
    saveButton.getProperties().set ("signalColour", true);
    addAndMakeVisible (saveButton);

    linkButton.setButtonText (text ("Get a token on discogs.com"));
    linkButton.setTooltip (text ("Opens discogs.com → Settings → Developers in your browser (log in, then \"Generate new token\")"));
    linkButton.onClick = [] { dig::web::open (juce::URL (kTokenPage)); };
    styleKey (linkButton);
    addAndMakeVisible (linkButton);

    doneButton.setButtonText ("DONE");
    doneButton.setTooltip (text ("Close the setup (Esc)"));
    doneButton.onClick = [this] { close(); if (onClose) onClose(); };
    styleKey (doneButton);
    addAndMakeVisible (doneButton);
}

void SetupSheet::rescanTools()
{
    tools[0] = ds::findYtDlp();
    tools[1] = ds::findFfmpeg();
    stemsInstalled = ds::isStemEngineInstalled();
    updateInstallButtons();
}

void SetupSheet::updateInstallButtons()
{
    const auto st = installer.get();
    const bool busy = st.kind == di::State::Kind::running;
    for (int k = 0; k < 2; ++k)
    {
        auto& b = installButtons[(size_t) k];
        const int tool = k == 0 ? 0 : 2;
        const bool mine = busy && st.part == partOf (tool);
        bool show = false;
        juce::String label, tip;
        if (mine)
        {
            show = true;
            label = "CANCEL";
            tip = text ("Stop the download – nothing half-finished is left behind");
        }
        else if (tool == 0)
        {
            const bool own = tools[0].found && di::isOwnYtDlp (tools[0].path);
            show = ! tools[0].found || own;
            label = own ? juce::String ("UPDATE") : text ("INSTALL · ") + juce::String (di::kYtDlpMegabytes) + " MB";
            tip = own ? text ("Get the newest yt-dlp – YouTube changes often, an old yt-dlp stops working")
                      : text ("Download yt-dlp from its official GitHub release (checked with its checksum) into Crate Cat's own folder");
        }
        else
        {
            show = ! stemsInstalled && di::supportsStemEngine();
            label = text ("INSTALL · ") + juce::String (di::kStemEngineMegabytes) + " MB";
            tip = text ("Download ONNX Runtime (Microsoft) and the HTDemucs stem model (checked with checksums) into Crate Cat's own folder");
        }
        b.setButtonText (label);
        b.setTooltip (tip);
        b.setVisible (show);
        b.setEnabled (mine || ! busy);
    }
}

void SetupSheet::install (int tool)
{
    const auto st = installer.get();
    if (st.kind == di::State::Kind::running)
    {
        if (st.part == partOf (tool))
            installer.cancel();
        return;
    }
    installer.start (partOf (tool));
    shownInstall = installer.get();
    updateInstallButtons();
    repaint();
}

void SetupSheet::open()
{
    saveProblem.clear();
    tokenField.clear();
    hasToken = ds::hasDiscogsToken();
    if (hasToken)
        checker.start();
    shownCheck = checker.get();
    shownInstall = installer.get();
    rescanTools();
    setVisible (true);
    toFront (false);
    startTimerHz (10);
    if (isShowing())
    {
        if (hasToken)
            grabKeyboardFocus();
        else
            tokenField.grabKeyboardFocus();
    }
    repaint();
}

void SetupSheet::close()
{
    stopTimer();
    tokenField.clear();   // nichts vom Token bleibt im Fenster stehen
    setVisible (false);
}

void SetupSheet::save()
{
    switch (ds::saveDiscogsToken (tokenField.getText()))
    {
        case ds::SaveResult::saved:
            tokenField.clear();
            saveProblem.clear();
            hasToken = true;
            checker.start();
            shownCheck = checker.get();
            break;
        case ds::SaveResult::tooShort:
            saveProblem = text ("That doesn't look like a token (too short) – nothing saved");
            break;
        case ds::SaveResult::writeFailed:
            saveProblem = text ("Couldn't save the token file – nothing saved");
            break;
    }
    repaint();
}

void SetupSheet::timerCallback()
{
    const auto inst = installer.get();
    if (inst.kind != shownInstall.kind || inst.generation != shownInstall.generation || inst.step != shownInstall.step
        || std::abs (inst.fraction - shownInstall.fraction) >= 0.01)
    {
        const bool finished = shownInstall.kind == di::State::Kind::running && inst.kind != di::State::Kind::running;
        shownInstall = inst;
        if (finished)
            rescanTools();
        else
            updateInstallButtons();
        repaint();
    }
    const auto now = checker.get();
    if (now.result != shownCheck.result || now.username != shownCheck.username || now.status != shownCheck.status)
    {
        shownCheck = now;
        repaint();
    }
}

juce::String SetupSheet::getTokenLine() const
{
    if (saveProblem.isNotEmpty())
        return saveProblem;
    if (! hasToken)
        return text ("No token yet – get one, paste it, press SAVE");
    return ds::describe (checker.get());
}

bool SetupSheet::isTokenOk() const
{
    return saveProblem.isEmpty() && hasToken && checker.get().result == ds::TokenCheck::Result::ok;
}

juce::String SetupSheet::getToolLine (int tool) const
{
    const auto inst = installer.get();
    if (tool != 1 && inst.part == partOf (tool) && inst.generation > 0)
    {
        if (inst.kind == di::State::Kind::running)
            return inst.step + " · " + juce::String (juce::roundToInt (inst.fraction * 100.0)) + " %";
        if (inst.kind == di::State::Kind::failed)
            return (tool == 0 && tools[0].found ? text ("Update failed · ") : text ("Error · ")) + inst.error;
    }
    if (tool == 2 && ! stemsInstalled && ! di::supportsStemEngine())
        return text ("Missing · needs an Apple Silicon Mac or 64-bit Windows");
    const bool found = tool < 2 ? tools[(size_t) tool].found : stemsInstalled;
    if (found)
    {
        const auto where = tool < 2 ? tools[(size_t) tool].path.getFullPathName() : ds::stemEngineDirectory();
        return text ("Ready · ") + where.replace (juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName(), "~");
    }
    return text ("Missing · ") + juce::String::fromUTF8 (toolTexts[tool].missing);
}

juce::String SetupSheet::getToolNeed (int tool) { return juce::String::fromUTF8 (toolTexts[tool].need); }
juce::String SetupSheet::getToolWhat (int tool) { return juce::String::fromUTF8 (toolTexts[tool].what); }

SetupSheet::Areas SetupSheet::areas() const
{
    Areas a;
    a.panel = getLocalBounds().reduced (14).withTrimmedTop (8);
    auto in = a.panel.reduced (24, 18);
    a.header = in.removeFromTop (44);
    in.removeFromTop (12);
    a.token = in.removeFromTop (170);
    {
        auto t = a.token;
        t.removeFromTop (20 + 40);           // Name + Erklärung
        t.removeFromTop (28 + 10);           // Link
        a.tokenField = t.removeFromTop (32);
        t.removeFromTop (10);
        a.tokenStatus = t.removeFromTop (28);
    }
    for (auto& r : a.tools)
    {
        in.removeFromTop (16);
        r = in.removeFromTop (88);
    }
    a.footer = in.removeFromBottom (20);
    return a;
}

void SetupSheet::resized()
{
    const auto a = areas();
    doneButton.setBounds (a.header.withTrimmedLeft (a.header.getWidth() - 120).withSizeKeepingCentre (120, 32));
    linkButton.setBounds (a.token.withTrimmedTop (60).removeFromTop (28).removeFromLeft (260));
    auto field = a.tokenField;
    saveButton.setBounds (field.removeFromRight (110));
    field.removeFromRight (10);
    tokenField.setBounds (field);
    for (int k = 0; k < 2; ++k)
    {
        auto row = a.tools[(size_t) (k == 0 ? 0 : 2)].withTrimmedTop (20 + 22 + 8).removeFromTop (28);
        installButtons[(size_t) k].setBounds (row.removeFromRight (160));
    }
}

void SetupSheet::paint (juce::Graphics& g)
{
    using namespace dig::theme;
    const PixelGrid pixelGrid (g, *this);   // Pixel auf dem Gerätepixel-Raster
    g.setGradientFill (juce::ColourGradient (body.brighter (0.05f), 0.0f, 0.0f, body.darker (0.12f), 0.0f, (float) getHeight(), false));
    g.fillAll();
    const auto a = areas();
    drawModule (g, a.panel, text ("Setup · What Crate Cat needs"));

    g.setColour (print);
    g.setFont (digits (30.0f));
    g.drawText ("SETUP", a.header.withWidth (140), juce::Justification::centredLeft, false);
    // Version · Build-Zeit · Host (stand früher im Kopf des Hauptfensters)
    printText (g, buildInfo, a.header.withTrimmedLeft (150).withTrimmedRight (140), 9.5f, print2);

    // Discogs-Token
    {
        auto t = a.token;
        auto head = t.removeFromTop (20);
        printText (g, "Discogs token", head, 11.0f, print);
        printText (g, "required", head, 9.5f, print2, juce::Justification::centredRight);
        printBody (g, text ("Crate Cat finds records in the Discogs database and needs your personal token for it – free, takes a "
                            "minute: log in on discogs.com, open Settings → Developers, press \"Generate new token\", paste it here."),
                   t.removeFromTop (40));
        const auto in = drawScreen (g, a.tokenStatus, 4).reduced (8, 0);
        const auto result = checker.get().result;
        const bool bad = saveProblem.isNotEmpty() || (hasToken && result == ds::TokenCheck::Result::rejected);
        const auto colour = isTokenOk() ? ledGreen : (bad ? pixError : (hasToken ? amber : pixDim));
        drawPixelText (g, getTokenLine(), in, 1, colour);
    }

    // Werkzeuge
    for (int i = 0; i < 3; ++i)
    {
        auto t = a.tools[(size_t) i];
        auto head = t.removeFromTop (20);
        printText (g, juce::String::fromUTF8 (toolTexts[i].name), head, 11.0f, print);
        printText (g, getToolNeed (i), head, 9.5f, print2, juce::Justification::centredRight);
        printBody (g, getToolWhat (i), t.removeFromTop (22));
        t.removeFromTop (8);
        const bool found = i < 2 ? tools[(size_t) i].found : stemsInstalled;
        auto row = t.removeFromTop (28);
        if (i != 1)
            row.removeFromRight (170);   // Platz für INSTALL / UPDATE / CANCEL
        const auto in = drawScreen (g, row, 4).reduced (8, 0);
        const auto line = getToolLine (i);
        const bool running = shownInstall.kind == di::State::Kind::running && i != 1 && shownInstall.part == partOf (i);
        const bool error = line.startsWith ("Error") || line.startsWith ("Update failed");
        drawPixelText (g, line, in, 1, running ? amber : (error ? pixError : (found ? ledGreen : (isRequired (i) ? pixError : amber))));
    }
    // unter der letzten Zeile (Stem-Engine): Hinweis zum Tempo (nur Windows)
    if (const auto note = di::stemSpeedNote(); note.isNotEmpty())
        printBody (g, note, a.tools[2].withY (a.tools[2].getBottom() - 6).withHeight (18));

    g.setColour (print2);
    g.setFont (font (11.5f));
    g.drawText (text ("Everything stays on this computer. The token is only ever sent to Discogs."),
                a.footer.withTrimmedTop (-18).removeFromTop (18), juce::Justification::centredLeft, true);
    // Pflicht-Hinweis aus den Discogs-API-Bedingungen
    g.drawText (text ("This application uses Discogs’ API but is not affiliated with, sponsored or endorsed by Discogs. "
                      "‘Discogs’ is a trademark of Zink Media, LLC."),
                a.footer, juce::Justification::centredLeft, true);
}

bool SetupSheet::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        close();
        if (onClose)
            onClose();
        return true;
    }
    // ⌘/Strg/Alt-Kombinationen (⌘S …) und die Leertaste (Transport) gehören dem Host bzw. dem Editor
    const auto mods = key.getModifiers();
    if (mods.isCommandDown() || mods.isCtrlDown() || mods.isAltDown() || key == juce::KeyPress::spaceKey)
        return false;
    return true;   // Pads spielen nicht, solange die Einrichtung offen ist
}
