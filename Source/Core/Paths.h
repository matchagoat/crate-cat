#pragma once

#include <JuceHeader.h>

// Ablageorte (eine Stelle für Mac + Windows)
//   Mac:     ~/Library/Application Support/Crate Cat        ~/Library/Caches/Crate Cat
//   Windows: %APPDATA%\Crate Cat                            %LOCALAPPDATA%\Crate Cat\Cache
namespace dig::paths
{
    inline juce::File appData()
    {
       #if JUCE_MAC
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Application Support/Crate Cat");
       #else
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Crate Cat");
       #endif
    }

    // Gemeinsamer Ordner für alle Nutzer – hier legt der Installer yt-dlp und die Stem-Engine ab (nur lesen)
    //   Mac: /Library/Application Support/Crate Cat      Windows: C:\ProgramData\Crate Cat
    inline juce::File sharedData()
    {
       #if JUCE_MAC
        return juce::File ("/Library/Application Support/Crate Cat");
       #else
        return juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory).getChildFile ("Crate Cat");
       #endif
    }

    inline juce::File caches()
    {
       #if JUCE_MAC
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Caches/Crate Cat");
       #elif JUCE_WINDOWS
        return juce::File::getSpecialLocation (juce::File::windowsLocalAppData).getChildFile ("Crate Cat/Cache");
       #else
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile (".cache/Crate Cat");
       #endif
    }

    // Pfad aus einem Projekt (evtl. von einem anderen Rechner/Betriebssystem) taugt hier für juce::File.
    // Windows: nur mit Laufwerk („C:\\…“) oder Freigabe („\\\\server\\…“) – „/Users/…“ vom Mac löste sonst jassertfalse aus.
    inline bool isLocalAbsolutePath (const juce::String& path)
    {
       #if JUCE_WINDOWS
        return (path.length() >= 3 && juce::CharacterFunctions::isLetter (path[0]) && path[1] == ':' && (path[2] == '\\' || path[2] == '/'))
               || path.startsWith ("\\\\");
       #else
        return juce::File::isAbsolutePath (path);
       #endif
    }

    // Programmname mit Endung (Windows: .exe)
    inline juce::String executable (const juce::String& name)
    {
       #if JUCE_WINDOWS
        return name + ".exe";
       #else
        return name;
       #endif
    }
}
