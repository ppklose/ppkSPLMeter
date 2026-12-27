#include "PluginEditor.h"
#include "VibrationCsv.h"
#include "VibrationReport.h"
#if JucePlugin_Build_Standalone
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif
#include <map>

static juce::File splmeterLastFolder()                              { return UserPrefs::lastUsedFolder(); }
static void splmeterSaveLastFolder (const juce::File& fileOrFolder) { UserPrefs::saveLastUsedFolder (fileOrFolder); }

// Copies settings from the pre-3.5.2 file (shared with JUCE's standalone wrapper)
// into UserPrefs on first launch after the update.
static void migrateLegacyPrefs (juce::PropertiesFile& prefs)
{
    if (prefs.containsKey ("processorState") || prefs.containsKey ("lightMode"))
        return;

    juce::PropertiesFile legacy (UserPrefs::legacyOptions());
    for (auto* key : { "basicMode", "lightMode", "lastUsedFolder" })
        if (legacy.containsKey (key))
            prefs.setValue (key, legacy.getValue (key));
}

bool SPLMeterAudioProcessorEditor::restoreProcessorState (SPLMeterAudioProcessor& p)
{
    juce::PropertiesFile prefs (UserPrefs::options());
    migrateLegacyPrefs (prefs);

    if (auto xml = juce::parseXML (prefs.getValue ("processorState")))
    {
        p.restoreStateXml (*xml);
        return true;
    }
    // No saved state yet: in the standalone app JUCE has already restored its own
    // copy; in a plugin the host has.
    return false;
}

void SPLMeterAudioProcessorEditor::saveSettings()
{
    juce::PropertiesFile prefs (UserPrefs::options());
    prefs.setValue ("basicMode", basicMode_);
    prefs.setValue ("lightMode", lightMode_);
    prefs.setValue ("windowWidth",    getWidth());
    prefs.setValue ("extendedHeight", basicMode_ ? extendedHeight_ : getHeight());
    if (auto xml = audioProcessor.createStateXml())
        prefs.setValue ("processorState", xml->toString());
}

void SPLMeterAudioProcessorEditor::loadSettings()
{
    juce::PropertiesFile prefs (UserPrefs::options());
    basicMode_      = prefs.getBoolValue ("basicMode", true);
    lightMode_      = prefs.getBoolValue ("lightMode", false);
    windowWidth_    = juce::jlimit (480, 3840, prefs.getIntValue ("windowWidth",    windowWidth_));
    extendedHeight_ = juce::jlimit (500, 2160, prefs.getIntValue ("extendedHeight", extendedHeight_));
}

//==============================================================================
SPLMeterAudioProcessorEditor::SPLMeterAudioProcessorEditor (SPLMeterAudioProcessor& p)
    : AudioProcessorEditor (&p), audioProcessor (p), log (p)
{
    addAndMakeVisible (meter);
    addAndMakeVisible (log);
    vibPanel.onUnitChange = [this] (vib::DisplayUnit u) { audioProcessor.setVibrationDisplayUnit (u); };
    addAndMakeVisible (vibPanel);

    resetButton.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff3a3a3c));
    resetButton.setColour (juce::TextButton::textColourOffId,  juce::Colour (0xffff453a));
    resetButton.onClick = [this]
    {
        audioProcessor.resetPeak();
        audioProcessor.resetSessionPeak();
        audioProcessor.resetNoiseDose();
        audioProcessor.clearLog();
        meter.reset();
    };
    addAndMakeVisible (resetButton);

    saveMenuButton.setColour (juce::TextButton::buttonColourId,  juce::Colour (0xff3a3a3c));
    saveMenuButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    saveMenuButton.setTooltip ("Save CSV log, WAV recording, screenshot or vibration report; save or load settings");
    saveMenuButton.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Save CSV...");
        menu.addItem (2, "Save WAV...");
        menu.addItem (3, "Save Screenshot...");
        menu.addSeparator();
        menu.addItem (4, "Save All...");
        menu.addSeparator();
        menu.addItem (7, "Save Vibration Report...", canSaveVibrationReport());
        menu.addSeparator();
        menu.addItem (5, "Save Settings...");
        menu.addItem (6, "Load Settings...");
        menu.showMenuAsync (
            juce::PopupMenu::Options().withTargetComponent (saveMenuButton),
            [this] (int result)
            {
                switch (result)
                {
                    case 1: doSaveCsv(); break;
                    case 2: doSaveWav(); break;
                    case 3: doSaveJpg(); break;
                    case 4: doSaveAll(); break;
                    case 5: doSaveSettingsJson(); break;
                    case 6: doLoadSettingsJson(); break;
                    case 7: doSaveVibrationReport(); break;
                    default: break;
                }
            });
    };
    addAndMakeVisible (saveMenuButton);

    // Real Time / File mode buttons
    auto setupModeBtn = [this] (juce::TextButton& btn)
    {
        btn.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff3a3a3c));
        btn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff5ac8fa));
        btn.setColour (juce::TextButton::textColourOffId,  juce::Colours::white);
        btn.setColour (juce::TextButton::textColourOnId,   juce::Colours::black);
        btn.setClickingTogglesState (false);
        addAndMakeVisible (btn);
    };
    setupModeBtn (realTimeButton);
    setupModeBtn (fileButton);

    realTimeButton.onClick = [this]
    {
        audioProcessor.setFileMode (false);
        fileMode = false;
        updateModeButtons();
    };

    fileButton.onClick = [this]
    {
        fileChooser = std::make_unique<juce::FileChooser> (
            "Open audio file", splmeterLastFolder(),
            "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
        fileChooser->launchAsync (
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [this] (const juce::FileChooser& fc)
            {
                auto file = fc.getResult();
                if (file == juce::File{}) return;
                splmeterSaveLastFolder (file);
                audioProcessor.loadFile (file);
                fileMode = true;
                updateModeButtons();
            });
    };

    updateModeButtons();

    // FAST / SLOW time-weight toggle buttons
    auto setupTimeBtn = [this] (juce::TextButton& btn, int index)
    {
        btn.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xff3a3a3c));
        btn.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff5ac8fa));
        btn.setColour (juce::TextButton::textColourOffId,  juce::Colours::white);
        btn.setColour (juce::TextButton::textColourOnId,   juce::Colours::black);
        btn.setClickingTogglesState (false);
        btn.onClick = [this, index]
        {
            auto* p = audioProcessor.apvts.getParameter ("splTimeWeight");
            p->setValueNotifyingHost (index == 0 ? 0.0f : 1.0f);
            audioProcessor.resetForModeSwitch();
            meter.reset();
            updateTimeWeightButtons();
        };
        addAndMakeVisible (btn);
    };
    setupTimeBtn (fastButton, 0);
    setupTimeBtn (slowButton, 1);
    updateTimeWeightButtons();

    holdTimeLabel.setFont (juce::Font (juce::FontOptions().withHeight (15.0f)));
    holdTimeLabel.setJustificationType (juce::Justification::centredRight);
    holdTimeLabel.setColour (juce::Label::textColourId,          juce::Colour (0xffaeaeb2));
    holdTimeLabel.setColour (juce::Label::outlineWhenEditingColourId, juce::Colour (0xff5ac8fa));
    holdTimeLabel.setEditable (true, true);
    holdTimeLabel.setTooltip ("Peak hold time (s) - click to edit");
    holdTimeLabel.onEditorShow = [this]
    {
        if (auto* ed = holdTimeLabel.getCurrentTextEditor())
        {
            float val = audioProcessor.apvts.getRawParameterValue ("peakHoldTime")->load();
            ed->setText (juce::String (val, 1), false);
            ed->selectAll();
        }
    };
    holdTimeLabel.onTextChange = [this]
    {
        float val = holdTimeLabel.getText()
                        .trim()
                        .getFloatValue();
        val = juce::jlimit (0.1f, 5.0f, val);
        if (auto* rp = dynamic_cast<juce::RangedAudioParameter*> (
                audioProcessor.apvts.getParameter ("peakHoldTime")))
            rp->setValueNotifyingHost (rp->convertTo0to1 (val));
    };
    addAndMakeVisible (holdTimeLabel);

    // Pause / Play button
    pauseButton.setTooltip ("Pause / Resume (M)");
    pauseButton.onClick = [this]
    {
        const bool nowPaused = pauseButton.getToggleState();
        if (nowPaused) recordPauseStart();
        else           recordPauseEnd();
        audioProcessor.setPaused (nowPaused);
    };
    addAndMakeVisible (pauseButton);

    // DAW sync toggle — only relevant for AU / VST3 (not Standalone)
    const bool isPlugin = (audioProcessor.wrapperType != juce::AudioProcessor::wrapperType_Standalone);
    dawSyncToggle.setColour (juce::ToggleButton::textColourId, juce::Colours::white);
    dawSyncToggle.setTooltip ("Sync measurement to DAW transport: only logs when DAW is playing");
    dawSyncToggle.onClick = [this]
    {
        audioProcessor.setDawSync (dawSyncToggle.getToggleState());
    };
    dawSyncToggle.setVisible (isPlugin);
    addAndMakeVisible (dawSyncToggle);

    // Monitor (mute) button - default OFF (muted)
    monitorButton.onClick = [this]
    {
        audioProcessor.setMonitorEnabled (monitorButton.getToggleState());
    };
    addAndMakeVisible (monitorButton);

    // Monitor gain knob (volume, dB) — 270° rotary
    monitorGainSlider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    monitorGainSlider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f,
                                           juce::MathConstants<float>::pi * 2.75f,
                                           true);
    monitorGainSlider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 52, 16);
    monitorGainSlider.setTextValueSuffix (" dB");
    monitorGainSlider.setColour (juce::Slider::rotarySliderFillColourId,    juce::Colour (0xff5ac8fa));
    monitorGainSlider.setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0xff3a3a3c));
    monitorGainSlider.setColour (juce::Slider::thumbColourId,               juce::Colour (0xff5ac8fa));
    monitorGainSlider.setColour (juce::Slider::textBoxTextColourId,         juce::Colours::white);
    monitorGainSlider.setColour (juce::Slider::textBoxOutlineColourId,      juce::Colours::transparentBlack);
    monitorGainSlider.setColour (juce::Slider::textBoxHighlightColourId,    juce::Colour (0xff5ac8fa));
    monitorGainSlider.setTooltip ("Monitor output volume");
    addAndMakeVisible (monitorGainSlider);
    monitorGainAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (
        audioProcessor.apvts, "monitorGain", monitorGainSlider);

    outputVUMeter.setTooltip ("Monitor output level (peak, dBFS)");
    addAndMakeVisible (outputVUMeter);

    // Basic / Extended mode toggle
    basicModeButton.setColour (juce::TextButton::buttonColourId,   juce::Colour (0xffff453a));  // red when Advanced
    basicModeButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff5ac8fa));  // blue when Basic
    basicModeButton.setColour (juce::TextButton::textColourOffId,  juce::Colours::white);
    basicModeButton.setColour (juce::TextButton::textColourOnId,   juce::Colour (0xff1c1c1e));
    basicModeButton.setClickingTogglesState (true);
    basicModeButton.setTooltip ("You are currently in basic mode, click to go advanced mode.");
    basicModeButton.onClick = [this]
    {
        basicMode_ = basicModeButton.getToggleState();
        basicModeButton.setButtonText (basicMode_ ? "Basic Mode" : "Advanced Mode");
        basicModeButton.setTooltip (basicMode_
            ? "You are currently in basic mode, click to go advanced mode."
            : "You are currently in advanced mode, click to go to basic mode.");
        log.setVisible (!basicMode_);
        meter.setPsychoVisible (!basicMode_);
        meter.setDinVisible (!basicMode_);
        toolsMenuButton.setVisible (!basicMode_);
        markerButton.setVisible (!basicMode_);
        pauseButton.setVisible (!basicMode_);
        dawSyncToggle.setVisible (!basicMode_);
        if (basicMode_ && spectrogramWindow != nullptr)
            spectrogramWindow->setVisible (false);
        if (basicMode_)
        {
            extendedHeight_ = getHeight();
            const int basicH = basicHeight();
            setResizeLimits (480, basicH, 3840, 2160);
            setSize (getWidth(), basicH);
        }
        else
        {
            setResizeLimits (480, 500, 3840, 2160);
            setSize (getWidth(), extendedHeight_);
        }

        saveSettings();
    };
    addAndMakeVisible (basicModeButton);

    // Settings button - opens the settings panel window
    settingsButton.setColour (juce::TextButton::buttonColourId,  juce::Colour (0xff3a3a3c));
    settingsButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    settingsButton.onClick = [this]
    {
        if (settingsWindow == nullptr)
            settingsWindow = std::make_unique<SettingsWindow> (audioProcessor, *this,
                [this] (bool e)     { log.setFftEnabled (e); },
                [this] (bool light) { applyTheme (light); });

        if (settingsWindow->isVisible())
        {
            settingsWindow->setVisible (false);
        }
        else
        {
            // Position below the settings button
            auto pos = localPointToGlobal (settingsButton.getBounds().getBottomLeft());
            settingsWindow->setTopLeftPosition (pos);
            settingsWindow->setVisible (true);
            settingsWindow->toFront (true);
        }
    };
    addAndMakeVisible (settingsButton);

    toolsMenuButton.setColour (juce::TextButton::buttonColourId,  juce::Colour (0xff3a3a3c));
    toolsMenuButton.setColour (juce::TextButton::textColourOffId, juce::Colours::white);
    toolsMenuButton.setTooltip ("Spectrogram and analysis tools");
    toolsMenuButton.onClick = [this]
    {
        juce::PopupMenu menu;
        menu.addItem (1, "Spectrogram");
        menu.addItem (4, "L_FFT");
        menu.addItem (3, "SoundDetective...");
        menu.addItem (5, "Long-term SPL");
        menu.addItem (6, "Impulse Fidelity");
#if ! JUCE_IOS
        menu.addSeparator();
        menu.addItem (7, "REW Measurement Sequencer...");
#endif
#if SPLMETER_HAS_VISQOL || JUCE_MAC
        menu.addItem (2, "ViSQOL");
#endif
        menu.showMenuAsync (
            juce::PopupMenu::Options().withTargetComponent (toolsMenuButton),
            [this] (int result)
            {
                auto openWindow = [this] (auto& winPtr, auto makeWindow)
                {
                    if (winPtr == nullptr) winPtr = makeWindow();
                    if (winPtr->isVisible())
                    {
                        winPtr->setVisible (false);
                    }
                    else
                    {
                        auto pos = localPointToGlobal (toolsMenuButton.getBounds().getBottomLeft());
                        winPtr->setTopLeftPosition (pos);
                        winPtr->setVisible (true);
                        winPtr->toFront (true);
                    }
                };

                if (result == 1)
                    openWindow (spectrogramWindow,
                                [this] { return std::make_unique<SpectrogramWindow> (audioProcessor); });
                else if (result == 4)
                    openWindow (lfftWindow,
                                [this] { return std::make_unique<LFFTWindow> (audioProcessor); });
                else if (result == 3)
                {
                    openWindow (soundDetectiveWindow,
                                [this] { return std::make_unique<SoundDetectiveWindow> (audioProcessor); });
                    soundDetectiveWindow->onEventsCleared = [this]
                    {
                        allSoundEvents_.clear();
                        log.setSoundEvents ({});
                    };
                }
                else if (result == 5)
                    openWindow (longTermSPLWindow,
                                [this] { return std::make_unique<LongTermSPLWindow> (audioProcessor); });
                else if (result == 6)
                    openWindow (impulseFidelityWindow,
                                [this] { return std::make_unique<ImpulseFidelityWindow> (audioProcessor); });
#if ! JUCE_IOS
                else if (result == 7)
                    openWindow (rewSequencerWindow,
                                [this] { return std::make_unique<RewUi::RewSequencerWindow> (audioProcessor, lightMode_); });
#endif
#if SPLMETER_HAS_VISQOL || JUCE_MAC
                else if (result == 2)
                {
                    if (visqolWindow == nullptr)
                        visqolWindow = std::make_unique<VisqolWindow>();
                    if (visqolWindow->isVisible())
                    {
                        visqolWindow->setVisible (false);
                    }
                    else
                    {
                        auto pos = localPointToGlobal (toolsMenuButton.getBounds().getBottomLeft());
                        visqolWindow->setTopLeftPosition (pos);
                        visqolWindow->setVisible (true);
                        visqolWindow->toFront (true);
                    }
                }
#endif
            });
    };
    addAndMakeVisible (toolsMenuButton);

    // Clock label (line 1 - auto-updates every second)
    clockLabel.setFont (juce::Font (juce::FontOptions().withName ("Courier New").withHeight (11.0f)));
    clockLabel.setColour (juce::Label::backgroundColourId, juce::Colour (0xff2c2c2e));
    clockLabel.setColour (juce::Label::textColourId,       juce::Colour (0xffaeaeb2));
    clockLabel.setText (juce::Time::getCurrentTime().toString (true, true, true, false),
                        juce::dontSendNotification);
    addAndMakeVisible (clockLabel);

    // Note field (lines 2-4 - free text)
    noteField.setMultiLine (true, false);
    noteField.setReturnKeyStartsNewLine (true);
    noteField.setScrollbarsShown (false);
    noteField.setFont (juce::Font (juce::FontOptions().withName ("Courier New").withHeight (11.0f)));
    noteField.setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff2c2c2e));
    noteField.setColour (juce::TextEditor::textColourId,       juce::Colours::white);
    noteField.setColour (juce::TextEditor::outlineColourId,    juce::Colour (0xff48484a));
    noteField.setColour (juce::TextEditor::focusedOutlineColourId, juce::Colour (0xff5ac8fa));
    addAndMakeVisible (noteField);

    markerButton.setTooltip ("Add a marker to the timeline (Shift+M)");
    markerButton.onClick = [this] { triggerMarker(); };
    addAndMakeVisible (markerButton);

    setResizable (true, true);
    // Restore UI settings (processor state was restored before the child components were built)
    loadSettings();
    dawSyncToggle.setToggleState (audioProcessor.isDawSync(), juce::dontSendNotification);

    basicModeButton.setToggleState (basicMode_, juce::dontSendNotification);
    basicModeButton.setButtonText (basicMode_ ? "Basic Mode" : "Advanced Mode");
    basicModeButton.setTooltip (basicMode_
        ? "You are currently in basic mode, click to go advanced mode."
        : "You are currently in advanced mode, click to go to basic mode.");
    log.setVisible (!basicMode_);
    toolsMenuButton.setVisible (!basicMode_);
    markerButton.setVisible (!basicMode_);
    pauseButton.setVisible (!basicMode_);
    dawSyncToggle.setVisible (!basicMode_);
    meter.setPsychoVisible (!basicMode_);
    meter.setDinVisible (!basicMode_);
    updateVibrationPanel();
    const int basicH = basicHeight();
    if (basicMode_)
    {
        setResizeLimits (480, basicH, 3840, 2160);
        setSize (windowWidth_, basicH);
    }
    else
    {
        setResizeLimits (480, 500, 3840, 2160);
        setSize (windowWidth_, extendedHeight_);
    }
    applyTheme (lightMode_);
    initialising_ = false;
    startTimerHz (30);
}

SPLMeterAudioProcessorEditor::~SPLMeterAudioProcessorEditor()
{
    stopTimer();
    saveSettings();
}

//==============================================================================
void SPLMeterAudioProcessorEditor::paint (juce::Graphics& g)
{
    const juce::Colour bgMain  = lightMode_ ? juce::Colour (0xfff2f2f7) : juce::Colour (0xff1c1c1e);
    const juce::Colour bgBar   = lightMode_ ? juce::Colour (0xffe5e5ea) : juce::Colour (0xff2c2c2e);
    const juce::Colour textPri = lightMode_ ? juce::Colour (0xff1c1c1e) : juce::Colours::white;
    const juce::Colour textFnt = lightMode_ ? juce::Colour (0xff8e8e93) : juce::Colour (0xff555558);

    g.fillAll (bgMain);

    // Title bar
    g.setColour (bgBar);
    g.fillRect (0, 0, getWidth(), 100);

    g.setFont (juce::Font (juce::FontOptions().withHeight (28.0f).withStyle ("Bold")));
    g.setColour (textPri);
    g.drawText ("SPLMeter", 0, 0, getWidth(), 52, juce::Justification::centred, false);

    // Build info strip at the bottom
    g.setFont (juce::Font (juce::FontOptions().withHeight (14.0f)));
    g.setColour (textFnt);
    g.drawText ("v" JucePlugin_VersionString "   Build: " + juce::String (__DATE__) + "  " + __TIME__,
                0, getHeight() - 22, getWidth(), 20,
                juce::Justification::centred, false);
}


void SPLMeterAudioProcessorEditor::resized()
{
    auto area = getLocalBounds();
    auto titleBar = area.removeFromTop (100);

    // Scale title-bar button widths proportionally so the layout fits on iPad
    // (reference width: 1800 px; minimum scale: 0.55 for 1024 pt iPad mini)
    const float ts = juce::jlimit (0.55f, 1.0f, (float) getWidth() / 1800.0f);
    auto tbL = [&] (int w) { return titleBar.removeFromLeft  (juce::roundToInt (w * ts)).reduced (10, 22); };
    auto tbR = [&] (int w) { return titleBar.removeFromRight (juce::roundToInt (w * ts)).reduced (10, 22); };

    settingsButton.setBounds  (tbL (160));
    saveMenuButton.setBounds  (tbL (140));
    toolsMenuButton.setBounds (tbL (140));
    pauseButton.setBounds     (tbL (50));
    dawSyncToggle.setBounds   (tbL (110));
    resetButton.setBounds     (tbR (160));
    basicModeButton.setBounds (tbR (160));
    {
        auto noteCol = titleBar.removeFromRight (juce::roundToInt (160 * ts)).reduced (4, 4);
        clockLabel.setBounds (noteCol.removeFromTop (20));
        noteField.setBounds  (noteCol);
        auto markerCol = titleBar.removeFromRight (juce::roundToInt (50 * ts)).reduced (4, 22);
        markerButton.setBounds (markerCol);
    }

    // Real Time / File / Monitor buttons — centred below the title text
    const int modeBtnW = juce::roundToInt (110 * ts);
    const int modeBtnH = 30;
    const int modeY    = 57;
    realTimeButton.setBounds (getWidth() / 2 - modeBtnW - 2, modeY, modeBtnW, modeBtnH);
    fileButton.setBounds     (getWidth() / 2 + 2,            modeY, modeBtnW, modeBtnH);
    monitorButton.setBounds  (getWidth() / 2 + 2 + modeBtnW + 6, modeY, modeBtnH, modeBtnH);
    monitorGainSlider.setBounds (monitorButton.getRight() + 4, 8, 60, 80);
    outputVUMeter.setBounds (monitorGainSlider.getRight() + 4, 4, 22, 84);

    // Basic mode shows only the top 215 px of the meter (no psycho/DIN rows)
    const int meterHeight = basicMode_ ? 215 : 270;
    auto meterArea = area.removeFromTop (meterHeight);
    meter.setBounds (meterArea);
    vibPanel.setBounds (area.removeFromTop (vibPanel.preferredHeight()));

    // FAST/SLOW buttons right-aligned in the numeric readout row of the meter
    // MeterComponent: margin=20, peakReadoutY=20, readoutH=40
    const int btnMargin = 20;
    const int btnW      = 70;
    const int btnH      = 32;
    const int btnY      = meterArea.getY() + 20 + (40 - btnH) / 2;
    slowButton.setBounds (meterArea.getRight() - btnMargin - btnW,       btnY, btnW, btnH);
    fastButton.setBounds (meterArea.getRight() - btnMargin - btnW * 2 - 4, btnY, btnW, btnH);
    const int holdLabelW = 130;
    holdTimeLabel.setBounds (fastButton.getX() - holdLabelW - 4, btnY, holdLabelW, btnH);
    meter.setReservedRight (meterArea.getRight() - holdTimeLabel.getX() + 12);

    area.removeFromBottom (24);   // reserve strip for build time

    if (!basicMode_)
        log.setBounds (area);
}

//==============================================================================
bool SPLMeterAudioProcessorEditor::updateVibrationPanel()
{
    using Kind = VibrationPanel::State::Kind;
    const int heightBefore = vibPanel.preferredHeight();

    const auto roles     = audioProcessor.getChannelRoles();
    const int  numInputs = juce::jmin (audioProcessor.getTotalNumInputChannels(), SensorConfig::kMaxInputs);

    // Accelerometer roles on inputs this device or bus does not have
    juce::StringArray missing;
    bool anyAccel = false, anyMic = false;
    for (int ch = 0; ch < SensorConfig::kMaxInputs; ++ch)
    {
        const auto r = roles[(size_t) ch];
        if (ch < numInputs)
            anyMic = anyMic || r == SensorRole::Mic;
        if (! SensorConfig::isAccel (r))
            continue;
        anyAccel = true;
        if (ch >= numInputs)
        {
            const char* axis[] = { "", "X", "Y", "Z", "uniaxial" };
            missing.add (audioProcessor.getChannelName (ch) + " (" + axis[(int) r] + ")");
        }
    }
    meter.setNoMicInput (numInputs > 0 && ! anyMic);

    VibrationPanel::State st;
    st.unit = audioProcessor.getVibrationDisplayUnit();
    const auto settings = audioProcessor.getVibrationSettings();
    st.tauSec = settings.tauSec;
    st.profileLabel = audioProcessor.getVibrationProfileLabel();
    st.mainLabel    = audioProcessor.getVibrationMainLabel();
    for (int a = 0; a < 3; ++a)
        st.k[a] = settings.k[a];
    st.exposureHours = audioProcessor.getAccelSensorInfo().exposureHours;
    st.limits        = audioProcessor.getAssessmentLimits();
    const auto missingText = missing.isEmpty() ? juce::String()
                           : missing.joinIntoString (", ") + (missing.size() == 1 ? " is" : " are")
                             + " not available on this input";

    const auto validity = audioProcessor.getSensorValidity();
    const bool fileVib = audioProcessor.isFileModeActive() && audioProcessor.fileHasAccelerometer();
    if (fileVib)
    {
        // Playback of an accelerometer recording: its own roles and calibration
        st.kind = Kind::Running;
        st.snap = audioProcessor.getVibrationSnapshot();
        if (! st.snap.valid)
        {
            st.snap = {};
            st.snap.quantity = (int) settings.quantity;
            const auto tracks = audioProcessor.getFileTracks();
            for (const auto& t : tracks)
            {
                switch (t.role)
                {
                    case SensorRole::AccelX:        st.snap.axisMask |= 1; break;
                    case SensorRole::AccelY:        st.snap.axisMask |= 2; break;
                    case SensorRole::AccelZ:        st.snap.axisMask |= 4; break;
                    case SensorRole::AccelUniaxial: st.snap.axisMask |= 1; st.snap.uniaxial = true; break;
                    case SensorRole::Mic:
                    case SensorRole::Off:           break;
                }
            }
            for (int a = 0; a < 3; ++a)
                st.snap.weighting[a] = (int) settings.weighting[a];
            st.snap.mainKind = (int) settings.main;
        }
        st.note = "file playback with recorded roles and calibration";
    }
    else if (! anyAccel)
    {
        st.kind = Kind::Hidden;
    }
    else if (! SensorConfig::isValid (validity))
    {
        st.kind = Kind::Message;
        st.messageIsError = true;
        st.message = "Accelerometer roles are invalid (an axis is assigned twice, or uniaxial is mixed with X/Y/Z)."
                     " Fix them in Settings > Inputs and Sensors.";
    }
    else if (validity == SensorConfig::Validity::NoAccelerometer)
    {
        st.kind = Kind::Message;
        st.message = missingText + ".";
    }
    else
    {
        st.kind = Kind::Running;
        st.snap = audioProcessor.getVibrationSnapshot();
        if (! st.snap.valid)
        {
            // Before the first readout: lay out the rows from the configuration
            st.snap = {};
            st.snap.quantity = (int) settings.quantity;
            for (int ch = 0; ch < numInputs; ++ch)
            {
                switch (roles[(size_t) ch])
                {
                    case SensorRole::AccelX:        st.snap.axisMask |= 1; break;
                    case SensorRole::AccelY:        st.snap.axisMask |= 2; break;
                    case SensorRole::AccelZ:        st.snap.axisMask |= 4; break;
                    case SensorRole::AccelUniaxial: st.snap.axisMask |= 1; st.snap.uniaxial = true; break;
                    case SensorRole::Mic:
                    case SensorRole::Off:           break;
                }
            }
            for (int a = 0; a < 3; ++a)
                st.snap.weighting[a] = (int) settings.weighting[a];
            st.snap.mainKind = (int) settings.main;
        }
        if (audioProcessor.isFileModeActive())
            st.note = "the played file has no accelerometer tracks";
        else if (missingText.isNotEmpty())
            st.note = missingText;
    }
    if (st.kind == Kind::Running)
        st.assessment = vib::assess (audioProcessor.getVibrationProfile(), st.snap, st.k, st.exposureHours, st.limits);
    vibPanel.setState (st);
    vibPanel.setVisible (st.kind != Kind::Hidden);
    return vibPanel.preferredHeight() != heightBefore;
}

void SPLMeterAudioProcessorEditor::updateModeButtons()
{
    realTimeButton.setToggleState (!fileMode, juce::dontSendNotification);
    fileButton.setToggleState     ( fileMode, juce::dontSendNotification);
}

void SPLMeterAudioProcessorEditor::updateTimeWeightButtons()
{
    int idx = static_cast<int> (audioProcessor.apvts.getRawParameterValue ("splTimeWeight")->load());
    fastButton.setToggleState (idx == 0, juce::dontSendNotification);
    slowButton.setToggleState (idx == 1, juce::dontSendNotification);
}

void SPLMeterAudioProcessorEditor::applyTheme (bool light)
{
    lightMode_ = light;

    const juce::Colour bgBtn   = light ? juce::Colour (0xffd1d1d6) : juce::Colour (0xff3a3a3c);
    const juce::Colour textOff = light ? juce::Colour (0xff1c1c1e) : juce::Colours::white;

    auto styleBtn = [&] (juce::TextButton& btn)
    {
        btn.setColour (juce::TextButton::buttonColourId,  bgBtn);
        btn.setColour (juce::TextButton::textColourOffId, textOff);
    };
    for (auto* b : { &settingsButton, &toolsMenuButton, &saveMenuButton })
        styleBtn (*b);

    dawSyncToggle.setColour (juce::ToggleButton::textColourId, textOff);

    monitorGainSlider.setColour (juce::Slider::rotarySliderFillColourId,    juce::Colour (0xff5ac8fa));
    monitorGainSlider.setColour (juce::Slider::rotarySliderOutlineColourId,
                                 light ? juce::Colour (0xffc7c7cc) : juce::Colour (0xff3a3a3c));
    monitorGainSlider.setColour (juce::Slider::thumbColourId,               juce::Colour (0xff5ac8fa));
    monitorGainSlider.setColour (juce::Slider::textBoxTextColourId,         textOff);
    monitorGainSlider.setColour (juce::Slider::textBoxOutlineColourId,      juce::Colours::transparentBlack);
    // Reset button keeps red text regardless of theme
    resetButton.setColour (juce::TextButton::buttonColourId,  bgBtn);
    resetButton.setColour (juce::TextButton::textColourOffId, juce::Colour (0xffff453a));

    // Mode + time-weight buttons keep their "on" accent colours; only restyle their off state
    for (auto* b : { &realTimeButton, &fileButton, &fastButton, &slowButton })
        styleBtn (*b);

    noteField.setColour (juce::TextEditor::backgroundColourId,
                         light ? juce::Colour (0xffe5e5ea) : juce::Colour (0xff2c2c2e));
    noteField.setColour (juce::TextEditor::textColourId,
                         light ? juce::Colour (0xff1c1c1e) : juce::Colours::white);
    noteField.setColour (juce::TextEditor::outlineColourId,
                         light ? juce::Colour (0xffb0b0b8) : juce::Colour (0xff48484a));
    noteField.repaint();

    meter.setLightMode (light);
    log.setLightMode   (light);
    vibPanel.setLightMode (light);
#if ! JUCE_IOS
    if (rewSequencerWindow != nullptr)
        rewSequencerWindow->setLightMode (light);
#endif

#if SPLMETER_HAS_VISQOL || JUCE_MAC
    if (visqolWindow != nullptr)
        visqolWindow->setLightMode (light);
#endif

    repaint();
    if (!initialising_) saveSettings();
}

//==============================================================================
// Save helpers
//==============================================================================
void SPLMeterAudioProcessorEditor::writeCsvRows (juce::OutputStream& stream,
                                                  const std::vector<LogEntry>& rows,
                                                  const std::vector<LogComponent::MarkerEvent>& markers,
                                                  vib::DisplayUnit vibUnit,
                                                  const juce::String& vibProfile)
{
    stream.writeText ("Timestamp,Peak dB SPL,Peak dBA SPL,Peak dBC SPL,"
                      "RMS dB SPL,RMS dBA SPL,RMS dBC SPL,"
                      "LAeq,LCeq,NC,NR,"
                      "Roughness (%),Fluctuation (%),Sharpness (acum),"
                      "Specific Loudness (sone),Psychoacoustic Annoyance,Marker"
                      + VibrationCsv::header() + "\n",
                      false, false, nullptr);

    // Build a lookup: for each marker, find the closest log entry timestamp
    // (within 200 ms) and assign the marker text to it.
    std::map<juce::int64, juce::String> markerByTs;
    for (const auto& mk : markers)
    {
        juce::int64 bestTs = 0;
        juce::int64 bestDist = 200; // max 200 ms snap distance
        for (const auto& e : rows)
        {
            juce::int64 dist = std::abs (e.timestampMs - mk.timestampMs);
            if (dist < bestDist) { bestDist = dist; bestTs = e.timestampMs; }
        }
        if (bestTs != 0)
            markerByTs[bestTs] = mk.text.isEmpty() ? juce::String ("*") : mk.text;
    }

    // Running energy sums for LAeq / LCeq, and per octave band for NC / NR
    double cumSumA = 0.0, cumSumC = 0.0;
    int cumCount = 0;
    noiserating::RunningLeq cumBands;

    for (const auto& e : rows)
    {
        cumSumA += std::pow (10.0, static_cast<double> (e.rmsDBASPL) / 10.0);
        cumSumC += std::pow (10.0, static_cast<double> (e.rmsDBCSPL) / 10.0);
        ++cumCount;
        float laeq = static_cast<float> (10.0 * std::log10 (cumSumA / cumCount));
        float lceq = static_cast<float> (10.0 * std::log10 (cumSumC / cumCount));
        noiserating::Bands entryBands;
        std::copy (e.octDb.begin(), e.octDb.end(), entryBands.begin());
        cumBands.add (entryBands);
        const auto bandLeq = cumBands.leq();
        const juce::String ncCell (noiserating::csvCell (noiserating::computeNC (bandLeq)));
        const juce::String nrCell (noiserating::csvCell (noiserating::computeNR (bandLeq)));

        auto it = markerByTs.find (e.timestampMs);
        juce::String markerText = (it != markerByTs.end()) ? it->second : juce::String();

        // Escape CSV: if marker text contains commas or quotes, wrap in quotes
        if (markerText.containsAnyOf (",\""))
            markerText = "\"" + markerText.replace ("\"", "\"\"") + "\"";

        juce::String line =
            juce::Time (e.timestampMs).toString (true, true, true, true) + ","
            + juce::String (e.peakSPL,         2) + ","
            + juce::String (e.peakDBASPL,       2) + ","
            + juce::String (e.peakDBCSPL,       2) + ","
            + juce::String (e.rmsSPL,           2) + ","
            + juce::String (e.rmsDBASPL,        2) + ","
            + juce::String (e.rmsDBCSPL,        2) + ","
            + juce::String (laeq,               2) + ","
            + juce::String (lceq,               2) + ","
            + ncCell + ","
            + nrCell + ","
            + juce::String (e.roughness,        2) + ","
            + juce::String (e.fluctuation,      2) + ","
            + juce::String (e.sharpness,        3) + ","
            + juce::String (e.loudnessSone,     3) + ","
            + juce::String (e.psychoAnnoyance,  3) + ","
            + markerText
            + VibrationCsv::columns (e.vib, vibUnit, vibProfile) + "\n";
        stream.writeText (line, false, false, nullptr);
    }
}

void SPLMeterAudioProcessorEditor::doSaveCsv()
{
    auto rows = audioProcessor.copyLog();
    if (rows.empty()) return;
    fileChooser = std::make_unique<juce::FileChooser> (
        "Save log as CSV",
        splmeterLastFolder().getChildFile ("SPLMeter.csv"),
        "*.csv");
    auto markers = markerEvents_;   // snapshot for async lambda
    const auto vibUnit    = audioProcessor.getVibrationDisplayUnit();
    const auto vibProfile = audioProcessor.getVibrationProfileKey();
    fileChooser->launchAsync (
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [rows, markers, vibUnit, vibProfile] (const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File{}) return;
            splmeterSaveLastFolder (file);
            juce::FileOutputStream stream (file);
            if (!stream.openedOk()) return;
            stream.setPosition (0); stream.truncate();
            writeCsvRows (stream, rows, markers, vibUnit, vibProfile);
        });
}

//==============================================================================
// Vibration report (spec §9): metadata dialog → file chooser → HTML
bool SPLMeterAudioProcessorEditor::canSaveVibrationReport() const
{
    const auto s = audioProcessor.getVibrationSnapshot();
    return s.valid && s.seconds > 0.0;
}

namespace
{
    juce::String reportDeviceName (SPLMeterAudioProcessor& p)
    {
       #if JucePlugin_Build_Standalone
        if (juce::JUCEApplicationBase::isStandaloneApp())
            if (auto* holder = juce::StandalonePluginHolder::getInstance())
                if (auto* dev = holder->deviceManager.getCurrentAudioDevice())
                    return dev->getName() + " (" + dev->getTypeName() + ")";
       #endif
        juce::ignoreUnused (p);
        return juce::String ("Plugin in ") + juce::PluginHostType().getHostDescription();
    }

    juce::String reportRoleName (SensorRole r)
    {
        switch (r)
        {
            case SensorRole::Mic:           return "Mic";
            case SensorRole::AccelX:        return "Accel X";
            case SensorRole::AccelY:        return "Accel Y";
            case SensorRole::AccelZ:        return "Accel Z";
            case SensorRole::AccelUniaxial: return "Accel (uniaxial)";
            case SensorRole::Off:           return "Off";
        }
        return {};
    }

    const char* const kReportKeys[5] = { "project", "location", "operator", "mounting", "notes" };
}

void SPLMeterAudioProcessorEditor::doSaveVibrationReport()
{
    if (! canSaveVibrationReport())
        return;

    auto stored = audioProcessor.getUiState().getOrCreateChildWithName ("Report", nullptr);
    auto* aw = new juce::AlertWindow ("Save Vibration Report",
                                      "Details for the report header (remembered for the next report):",
                                      juce::MessageBoxIconType::NoIcon);
    const char* labels[5] = { "Project:", "Location / measurement point:", "Operator:", "Sensor mounting:", "Notes:" };
    for (int i = 0; i < 5; ++i)
        aw->addTextEditor (kReportKeys[i], stored.getProperty (kReportKeys[i], juce::String()).toString(), labels[i]);
    aw->addButton ("Continue", 1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel",   0, juce::KeyPress (juce::KeyPress::escapeKey));

    aw->enterModalState (true, juce::ModalCallbackFunction::create ([this, aw] (int result)
    {
        std::unique_ptr<juce::AlertWindow> owner (aw);
        if (result != 1)
            return;

        auto node = audioProcessor.getUiState().getOrCreateChildWithName ("Report", nullptr);
        for (auto* key : kReportKeys)
            node.setProperty (key, aw->getTextEditorContents (key).trim(), nullptr);

        // Collect everything now; the file chooser is asynchronous
        VibrationReport::Input in;
        in.meta = { aw->getTextEditorContents ("project").trim(), aw->getTextEditorContents ("location").trim(),
                    aw->getTextEditorContents ("operator").trim(), aw->getTextEditorContents ("mounting").trim(),
                    aw->getTextEditorContents ("notes").trim() };
        in.version       = JucePlugin_VersionString;
        in.created       = juce::Time::getCurrentTime();
        in.device        = reportDeviceName (audioProcessor);
        in.sampleRate    = audioProcessor.getSampleRate();
        const auto info  = audioProcessor.getAccelSensorInfo();
        in.serial        = info.serial;
        in.lowerLimitHz  = info.lowerLimitHz;
        in.upperLimitHz  = info.upperLimitHz;
        in.exposureHours = info.exposureHours;
        in.profile       = audioProcessor.getVibrationProfile();
        in.profileLabel  = audioProcessor.getVibrationProfileLabel();
        in.mainLabel     = audioProcessor.getVibrationMainLabel();
        in.settings      = audioProcessor.getVibrationSettings();
        in.unit          = audioProcessor.getVibrationDisplayUnit();
        in.snap          = audioProcessor.getVibrationSnapshot();
        in.limits        = audioProcessor.getAssessmentLimits();
        in.log           = audioProcessor.copyLog();
        in.timeWeighting = audioProcessor.apvts.getRawParameterValue ("splTimeWeight")->load() > 0.5f ? "S" : "F";

        if (audioProcessor.isFileModeActive() && audioProcessor.fileHasAccelerometer())
        {
            for (const auto& t : audioProcessor.getFileTracks())
            {
                in.channels.push_back ({ t.name.isNotEmpty() ? t.name : "Track " + juce::String (t.input + 1),
                                         reportRoleName (t.role), t.calDb, "from the recording",
                                         SensorConfig::isAccel (t.role) });
                in.hasMic = in.hasMic || t.role == SensorRole::Mic;
            }
            in.device = "File playback";
        }
        else
        {
            const int numInputs = juce::jmin (audioProcessor.getTotalNumInputChannels(), SensorConfig::kMaxInputs);
            for (int ch = 0; ch < numInputs; ++ch)
            {
                const auto role = audioProcessor.getChannelRole (ch);
                const bool muted = audioProcessor.apvts.getRawParameterValue ("channelMute" + juce::String (ch))->load() > 0.5f;
                if (muted && role == SensorRole::Mic)
                    continue;
                const bool accel = SensorConfig::isAccel (role);
                in.channels.push_back ({ audioProcessor.getChannelName (ch), reportRoleName (role),
                                         accel ? audioProcessor.getAccelCalDb (ch) : 0.0,
                                         accel ? audioProcessor.getAccelCalInfo (ch) : juce::String(), accel });
                in.hasMic = in.hasMic || (role == SensorRole::Mic && ! muted);
            }
        }
        for (const auto& m : markerEvents_)
            in.events.push_back ({ m.timestampMs, 0, m.text, false });
        for (const auto& p : pauseEvents_)
            in.events.push_back ({ p.startMs, p.durationMs, {}, true });

        fileChooser = std::make_unique<juce::FileChooser> (
            "Save vibration report", splmeterLastFolder().getChildFile (VibrationReport::suggestedFileName (in)), "*.html");
        fileChooser->launchAsync (
            juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                | juce::FileBrowserComponent::warnAboutOverwriting,
            [in] (const juce::FileChooser& fc)
            {
                auto file = fc.getResult();
                if (file == juce::File{}) return;
                if (! file.hasFileExtension ("html;htm"))
                    file = file.withFileExtension ("html");
                splmeterSaveLastFolder (file);
                if (! file.replaceWithText (VibrationReport::generateHtml (in), false, false, "\n"))
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon,
                                                            "Save Vibration Report", "Could not write " + file.getFullPathName());
            });
    }), false);
}

void SPLMeterAudioProcessorEditor::doSaveWav()
{
    fileChooser = std::make_unique<juce::FileChooser> (
        "Save recording as WAV",
        splmeterLastFolder().getChildFile ("SPLMeter.wav"),
        "*.wav");
    fileChooser->launchAsync (
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File{}) return;
            splmeterSaveLastFolder (file);
            audioProcessor.saveWavToFile (file);
        });
}

void SPLMeterAudioProcessorEditor::doSaveJpg()
{
    auto snapshot = createComponentSnapshot (getLocalBounds());
    fileChooser = std::make_unique<juce::FileChooser> (
        "Save snapshot as JPEG",
        splmeterLastFolder().getChildFile ("SPLMeter.jpg"),
        "*.jpg");
    fileChooser->launchAsync (
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [snapshot] (const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File{}) return;
            splmeterSaveLastFolder (file);
            juce::FileOutputStream stream (file);
            if (!stream.openedOk()) return;
            stream.setPosition (0); stream.truncate();
            juce::JPEGImageFormat jpeg;
            jpeg.setQuality (0.95f);
            jpeg.writeImageToStream (snapshot, stream);
        });
}

void SPLMeterAudioProcessorEditor::doSaveAll()
{
    auto rows     = audioProcessor.copyLog();
    auto markers  = markerEvents_;
    auto snapshot = createComponentSnapshot (getLocalBounds());
    const auto vibUnit    = audioProcessor.getVibrationDisplayUnit();
    const auto vibProfile = audioProcessor.getVibrationProfileKey();
    fileChooser = std::make_unique<juce::FileChooser> (
        "Choose destination folder", splmeterLastFolder());
    fileChooser->launchAsync (
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this, rows, markers, snapshot, vibUnit, vibProfile] (const juce::FileChooser& fc)
        {
            auto folder = fc.getResult();
            if (folder == juce::File{} || !folder.isDirectory()) return;
            splmeterSaveLastFolder (folder);

            auto ts   = juce::Time::getCurrentTime().formatted ("%Y-%m-%d_%H-%M-%S");
            auto base = folder.getChildFile ("SPLMeter_" + ts);

            // CSV
            if (!rows.empty())
            {
                juce::FileOutputStream csv (base.withFileExtension ("csv"));
                if (csv.openedOk()) { csv.setPosition (0); csv.truncate(); writeCsvRows (csv, rows, markers, vibUnit, vibProfile); }
            }

            // WAV
            audioProcessor.saveWavToFile (base.withFileExtension ("wav"));

            // JPG
            juce::FileOutputStream jpg (base.withFileExtension ("jpg"));
            if (jpg.openedOk())
            {
                jpg.setPosition (0); jpg.truncate();
                juce::JPEGImageFormat jpeg;
                jpeg.setQuality (0.95f);
                jpeg.writeImageToStream (snapshot, jpg);
            }
        });
}

void SPLMeterAudioProcessorEditor::doSaveSettingsJson()
{
    settingsJsonChooser_ = std::make_unique<juce::FileChooser> (
        "Save Settings",
        splmeterLastFolder().getChildFile ("SPLMeter_settings.json"),
        "*.json");

    settingsJsonChooser_->launchAsync (
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File{}) return;
            if (file.getFileExtension().isEmpty())
                file = file.withFileExtension ("json");

            auto getRaw = [&] (const char* id)
            {
                return audioProcessor.apvts.getRawParameterValue (id)->load();
            };
            auto getBool = [&] (const char* id) -> bool { return getRaw (id) > 0.5f; };
            auto getInt  = [&] (const char* id) -> int  { return static_cast<int> (getRaw (id)); };

            // Root
            juce::var root (new juce::DynamicObject());
            auto* r = root.getDynamicObject();
            r->setProperty ("version", juce::var ("2.8"));

            // UI state
            juce::var ui (new juce::DynamicObject());
            ui.getDynamicObject()->setProperty ("basicMode", basicMode_);
            ui.getDynamicObject()->setProperty ("lightMode",  lightMode_);
            ui.getDynamicObject()->setProperty ("noteField",  noteField.getText());
            r->setProperty ("ui", ui);

            // APVTS scalar parameters
            juce::var params (new juce::DynamicObject());
            auto* p = params.getDynamicObject();
            p->setProperty ("calOffset",           getRaw ("calOffset"));
            p->setProperty ("peakHoldTime",         getRaw ("peakHoldTime"));
            p->setProperty ("splTimeWeight",         getInt ("splTimeWeight"));
            p->setProperty ("logDuration",           getRaw ("logDuration"));
            p->setProperty ("fftGain",               getRaw ("fftGain"));
            p->setProperty ("fftSmoothing",          getRaw ("fftSmoothing"));
            p->setProperty ("monitorGain",           getRaw ("monitorGain"));
            p->setProperty ("spectroGain",           getRaw ("spectroGain"));
            p->setProperty ("fftPeakHold",           getBool ("fftPeakHold"));
            p->setProperty ("fftDisplayMode",        getInt  ("fftDisplayMode"));
            p->setProperty ("fftBandRes",            getInt  ("fftBandRes"));
            p->setProperty ("fftWindowType",         getInt  ("fftWindowType"));
            p->setProperty ("fftOverlap",            getInt  ("fftOverlap"));
            p->setProperty ("fftRTAMode",            getBool ("fftRTAMode"));
            p->setProperty ("fftDual",               getBool ("fftDual"));
            p->setProperty ("fftSource",             getInt  ("fftSource"));
            p->setProperty ("bandpassEnabled",       getBool ("bandpassEnabled"));
            p->setProperty ("line94Enabled",         getBool ("line94Enabled"));
            p->setProperty ("correctionEnabled",     getBool ("correctionEnabled"));
            p->setProperty ("graphOverlayEnabled",   getBool ("graphOverlayEnabled"));
            p->setProperty ("graphOverlay2Enabled",  getBool ("graphOverlay2Enabled"));
            p->setProperty ("fftLowerFreq",          getRaw ("fftLowerFreq"));
            p->setProperty ("fftUpperFreq",          getRaw ("fftUpperFreq"));
            p->setProperty ("splYMin",               getRaw ("splYMin"));
            p->setProperty ("splYMax",               getRaw ("splYMax"));
            r->setProperty ("parameters", params);

            // Channel mutes & names
            juce::Array<juce::var> mutes, names;
            for (int i = 0; i < 32; ++i)
            {
                bool muted = audioProcessor.apvts.getRawParameterValue (
                    "channelMute" + juce::String (i))->load() > 0.5f;
                mutes.add (juce::var (muted));
                names.add (juce::var (audioProcessor.getChannelName (i)));
            }
            r->setProperty ("channelMutes", juce::var (mutes));
            r->setProperty ("channelNames", juce::var (names));

            // MIDI CCs
            juce::var midi (new juce::DynamicObject());
            for (int i = 0; i < SPLMeterAudioProcessor::kNumMidiParams; ++i)
                midi.getDynamicObject()->setProperty (
                    SPLMeterAudioProcessor::kMidiParamIds[i],
                    audioProcessor.getMidiCC (i));
            r->setProperty ("midiCC", midi);

            // Sensor roles, accelerometer calibration and settings (vibration spec §8)
            r->setProperty ("inputs", audioProcessor.getInputsJson());
            r->setProperty ("accel",  audioProcessor.getAccelJson());

            splmeterSaveLastFolder (file);
            file.replaceWithText (juce::JSON::toString (root, true));
        });
}

void SPLMeterAudioProcessorEditor::doLoadSettingsJson()
{
    settingsJsonChooser_ = std::make_unique<juce::FileChooser> (
        "Load Settings", splmeterLastFolder(), "*.json");

    settingsJsonChooser_->launchAsync (
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File{}) return;

            auto parsed = juce::JSON::parse (file.loadFileAsString());
            if (!parsed.isObject()) return;

            // Helper: set an APVTS parameter by denormalised value
            auto setParam = [&] (const juce::String& id, float denorm)
            {
                if (auto* param = audioProcessor.apvts.getParameter (id))
                    param->setValueNotifyingHost (param->convertTo0to1 (denorm));
            };

            // UI state
            if (auto* ui = parsed["ui"].getDynamicObject())
            {
                noteField.setText (ui->getProperty ("noteField").toString(), false);
                applyTheme (static_cast<bool> (ui->getProperty ("lightMode")));
                basicModeButton.setToggleState (
                    static_cast<bool> (ui->getProperty ("basicMode")),
                    juce::sendNotification);
            }

            // APVTS scalar parameters
            if (auto* p = parsed["parameters"].getDynamicObject())
            {
                auto applyF = [&] (const char* id)
                {
                    if (p->hasProperty (id))
                        setParam (id, (float)(double) p->getProperty (id));
                };
                auto applyI = [&] (const char* id)
                {
                    if (p->hasProperty (id))
                        setParam (id, (float)(int) p->getProperty (id));
                };
                auto applyB = [&] (const char* id)
                {
                    if (p->hasProperty (id))
                        setParam (id, static_cast<bool> (p->getProperty (id)) ? 1.0f : 0.0f);
                };

                applyF ("calOffset");         applyF ("peakHoldTime");
                applyI ("splTimeWeight");      applyF ("logDuration");
                applyF ("fftGain");            applyF ("fftSmoothing");
                applyF ("monitorGain");        applyF ("spectroGain");
                applyB ("fftPeakHold");        applyI ("fftDisplayMode");
                applyI ("fftBandRes");         applyI ("fftWindowType");
                applyI ("fftOverlap");         applyB ("fftRTAMode");
                // fftSource supersedes fftDual; files from ≤ 3.5.2 only have fftDual
                if (p->hasProperty ("fftSource"))
                    audioProcessor.setFftSource ((int) p->getProperty ("fftSource"));
                else if (p->hasProperty ("fftDual"))
                    audioProcessor.setFftSource (static_cast<bool> (p->getProperty ("fftDual"))
                                                     ? SPLMeterAudioProcessor::FftSourceDual
                                                     : SPLMeterAudioProcessor::FftSourceMix);
                applyB ("bandpassEnabled");    applyB ("line94Enabled");
                applyB ("correctionEnabled");  applyB ("graphOverlayEnabled");
                applyB ("graphOverlay2Enabled");
                applyF ("fftLowerFreq");       applyF ("fftUpperFreq");
                applyF ("splYMin");            applyF ("splYMax");
            }

            // Channel mutes
            if (auto* mutes = parsed["channelMutes"].getArray())
                for (int i = 0; i < juce::jmin (32, mutes->size()); ++i)
                    setParam ("channelMute" + juce::String (i),
                              static_cast<bool> ((*mutes)[i]) ? 1.0f : 0.0f);

            // Channel names
            if (auto* names = parsed["channelNames"].getArray())
                for (int i = 0; i < juce::jmin (32, names->size()); ++i)
                    audioProcessor.setChannelName (i, (*names)[i].toString());

            // MIDI CCs
            if (auto* midi = parsed["midiCC"].getDynamicObject())
                for (int i = 0; i < SPLMeterAudioProcessor::kNumMidiParams; ++i)
                {
                    const char* id = SPLMeterAudioProcessor::kMidiParamIds[i];
                    if (midi->hasProperty (id))
                        audioProcessor.setMidiCC (i, (int) midi->getProperty (id));
                }

            // Sensor roles + accelerometer (absent in files from ≤ 3.5.2: unchanged)
            audioProcessor.setInputsAndAccelFromJson (parsed["inputs"], parsed["accel"]);

            // Refresh settings window channel names if open
            if (settingsWindow != nullptr)
                if (auto* sc = dynamic_cast<SettingsComponent*> (
                        settingsWindow->getContentComponent()))
                    sc->refreshChannelNames();

            splmeterSaveLastFolder (file);
            updateTimeWeightButtons();
            saveSettings();  // persist to disk
        });
}

//==============================================================================
void SPLMeterAudioProcessorEditor::recordPauseStart()
{
    pendingPauseWallMs_    = juce::Time::currentTimeMillis();
    pendingPauseAnalysisMs_ = pendingPauseWallMs_ - audioProcessor.getPauseOffsetMs();
}

void SPLMeterAudioProcessorEditor::recordPauseEnd()
{
    if (pendingPauseWallMs_ == 0) return;
    const juce::int64 dur = juce::Time::currentTimeMillis() - pendingPauseWallMs_;
    pauseEvents_.push_back (LogComponent::PauseEvent { pendingPauseAnalysisMs_, dur });
    pendingPauseWallMs_ = 0;
}

void SPLMeterAudioProcessorEditor::triggerMarker()
{
    const juce::int64 nowMs = juce::Time::currentTimeMillis() - audioProcessor.getPauseOffsetMs();

    auto* aw = new juce::AlertWindow ("Add Marker", "Enter marker text (or leave empty):",
                                       juce::MessageBoxIconType::NoIcon);
    aw->addTextEditor ("markerText", "", "Label:");
    aw->addButton ("OK",     1, juce::KeyPress (juce::KeyPress::returnKey));
    aw->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    aw->enterModalState (true, juce::ModalCallbackFunction::create (
        [this, nowMs, aw] (int result)
        {
            juce::String text;
            if (result == 1)
                text = aw->getTextEditorContents ("markerText").trim();

            markerEvents_.push_back (LogComponent::MarkerEvent { nowMs, text });
            log.setMarkerEvents (markerEvents_);
            delete aw;
        }), false);

    // Defer focus until after the window is on screen
    juce::Timer::callAfterDelay (50, [aw]
    {
        if (auto* te = aw->getTextEditor ("markerText"))
            te->grabKeyboardFocus();
    });
}

void SPLMeterAudioProcessorEditor::parentHierarchyChanged()
{
   #if JUCE_WINDOWS
    // In the Windows standalone build, JUCE's StandaloneFilterWindow only enables
    // the minimise + close title-bar buttons. Add a maximise button too, so the
    // resizable window can be maximised. Guarded to the standalone app so plugin
    // (VST3/AU) host windows are never touched.
    if (juce::JUCEApplicationBase::isStandaloneApp())
        if (auto* dw = findParentComponentOfClass<juce::DocumentWindow>())
            dw->setTitleBarButtonsRequired (juce::DocumentWindow::minimiseButton
                                          | juce::DocumentWindow::maximiseButton
                                          | juce::DocumentWindow::closeButton, false);
   #endif
}

bool SPLMeterAudioProcessorEditor::keyPressed (const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();

    // Ctrl/Cmd+M → toggle monitor (output) mute
    if (key.getKeyCode() == 'M'
        && (mods.isCtrlDown() || mods.isCommandDown())
        && ! mods.isShiftDown())
    {
        const bool newOn = ! audioProcessor.isMonitorEnabled();
        audioProcessor.setMonitorEnabled (newOn);
        monitorButton.setToggleState (newOn, juce::dontSendNotification);
        return true;
    }

    // Shift+M → add marker
    if (key.getTextCharacter() == 'M' && mods.isShiftDown())
    {
        triggerMarker();
        return true;
    }

    // m (without shift / ctrl / cmd) → toggle pause
    if (key.getTextCharacter() == 'm' && ! mods.isShiftDown()
        && ! mods.isCtrlDown() && ! mods.isCommandDown())
    {
        const bool nowPaused = !audioProcessor.isPaused();
        if (nowPaused) recordPauseStart();
        else           recordPauseEnd();
        audioProcessor.setPaused (nowPaused);
        pauseButton.setToggleState (nowPaused, juce::dontSendNotification);
        return true;
    }
    return false;
}

//==============================================================================
void SPLMeterAudioProcessorEditor::timerCallback()
{
    // Persist every ~2 s (written only when something changed) so settings also
    // survive a crash or force-quit, not just a clean exit.
    if (++settingsSaveTicks_ >= 60)
    {
        settingsSaveTicks_ = 0;
        saveSettings();
    }

    // IEC 61672 SPL = time-weighted RMS (FAST/SLOW). The bargraph follows this;
    // the in-meter hold tick captures the maximum recent reading (Lmax-style).
    meter.setValues (audioProcessor.getRMSSPL(),
                     audioProcessor.getRMSDBASPL(),
                     audioProcessor.getRMSDBCSPL(),
                     audioProcessor.getRoughness(),
                     audioProcessor.getFluctuation(),
                     audioProcessor.getSharpness(),
                     audioProcessor.getLoudnessSone(),
                     audioProcessor.getPsychoAnnoyance(),
                     audioProcessor.getImpulsiveness(),
                     audioProcessor.getTonality());
    meter.setPeak (audioProcessor.getPeakSPL());

    if (updateVibrationPanel())
    {
        if (basicMode_)
        {
            setResizeLimits (480, basicHeight(), 3840, 2160);
            setSize (getWidth(), basicHeight());
        }
        resized();
    }

    // Compute LAeq / LCeq from log entries (energy average over logDuration)
    // and DIN 15905-5 LAeq,30min (sliding 30-min window over the available log)
    {
        auto logEntries = audioProcessor.copyLog();
        float laeq = 0.0f, lceq = 0.0f;
        float laeq30 = -999.0f;
        if (!logEntries.empty())
        {
            double sumA = 0.0, sumC = 0.0;
            for (const auto& e : logEntries)
            {
                sumA += std::pow (10.0, static_cast<double> (e.rmsDBASPL) / 10.0);
                sumC += std::pow (10.0, static_cast<double> (e.rmsDBCSPL) / 10.0);
            }
            double n = static_cast<double> (logEntries.size());
            laeq = static_cast<float> (10.0 * std::log10 (sumA / n));
            lceq = static_cast<float> (10.0 * std::log10 (sumC / n));

            // DIN 15905-5: LAeq over the last 30 min (1 800 000 ms)
            const juce::int64 latestMs = logEntries.back().timestampMs;
            constexpr juce::int64 kWindowMs = 30 * 60 * 1000;
            double sumA30 = 0.0;
            int    n30    = 0;
            for (auto it = logEntries.rbegin(); it != logEntries.rend(); ++it)
            {
                if (latestMs - it->timestampMs > kWindowMs)
                    break;
                sumA30 += std::pow (10.0, static_cast<double> (it->rmsDBASPL) / 10.0);
                ++n30;
            }
            if (n30 > 0)
                laeq30 = static_cast<float> (10.0 * std::log10 (sumA30 / n30));
        }
        meter.setLeq (laeq, lceq);
        updateNoiseRatings (logEntries);
        meter.setDinValues (laeq30, audioProcessor.getSessionPeakDBCSPL());
        meter.setNioshDose (audioProcessor.getNoiseDosePct());

        // TA Lärm: Lr ≈ LAeq over the available log; day/night by wall-clock hour;
        // limits and short label come from the apvts choice param.
        struct TaLaermCat { const char* shortLbl; float dayLim; float nightLim; };
        static const TaLaermCat kCats[] = {
            { "GI",  70.0f, 70.0f },
            { "GE",  65.0f, 50.0f },
            { "MI",  60.0f, 45.0f },
            { "WA",  55.0f, 40.0f },
            { "WR",  50.0f, 35.0f },
            { "Kur", 45.0f, 35.0f },
        };
        const int catIdx = juce::jlimit (0, 5,
            static_cast<int> (audioProcessor.apvts.getRawParameterValue ("taLaermCategory")->load()));
        const auto& cat   = kCats[catIdx];
        const int   hour  = juce::Time::getCurrentTime().getHours();
        const bool  night = (hour < 6) || (hour >= 22);
        meter.setTaLaerm (logEntries.empty() ? -999.0f : laeq,
                          night, cat.dayLim, cat.nightLim, cat.shortLbl);
    }

    float holdSecs = audioProcessor.apvts.getRawParameterValue ("peakHoldTime")->load();
    meter.setHoldDuration (static_cast<double> (holdSecs) * 1000.0);
    if (!holdTimeLabel.isBeingEdited())
        holdTimeLabel.setText ("Hold time: " + juce::String (holdSecs, 1) + " s", juce::dontSendNotification);

    // Update clock label — show wall-clock time of last recorded data point
    {
        const juce::int64 wallMs = audioProcessor.getLastEntryWallMs();
        const auto t = wallMs > 0 ? juce::Time (wallMs) : juce::Time::getCurrentTime();
        if (t.getSeconds() != lastClockSecond_)
        {
            lastClockSecond_ = t.getSeconds();
            clockLabel.setText (t.toString (true, true, true, false),
                                juce::dontSendNotification);
        }
    }

    updateTimeWeightButtons();

    // Pause button: keep toggle state in sync with processor (may be changed externally)
    pauseButton.setToggleState (audioProcessor.isPaused(), juce::dontSendNotification);

    // Monitor button: keep in sync with processor (may be toggled from Long-term SPL window)
    monitorButton.setToggleState (audioProcessor.isMonitorEnabled(), juce::dontSendNotification);

    // Real Time / File buttons: reflect the processor's file-mode state. This picks
    // up Long-term SPL playback start/stop, window close, and end-of-file auto-stop.
    {
        const bool procFileMode = audioProcessor.isFileModeActive();
        if (fileMode != procFileMode)
        {
            fileMode = procFileMode;
            updateModeButtons();
        }
    }

    // Output VU meter: linear peak per channel from audio thread
    outputVUMeter.setLevels (audioProcessor.getOutputPeakL(),
                             audioProcessor.getOutputPeakR());

    // DAW sync indicator: dim the dawSyncToggle when synced but DAW is stopped
    if (audioProcessor.isDawSync())
        dawSyncToggle.setAlpha (audioProcessor.isDawPlaying() ? 1.0f : 0.5f);
    else
        dawSyncToggle.setAlpha (1.0f);

    // Apply correction file metadata (Sens Factor → calOffset, SERNO → noteField)
    if (audioProcessor.correctionMetaReady_.exchange (false))
    {
        if (audioProcessor.correctionSerno_.isNotEmpty())
            noteField.setText ("SERNO: " + audioProcessor.correctionSerno_,
                               juce::dontSendNotification);
    }

    // Poll sound detection events and forward to log and detective window
    {
        auto newEvents = audioProcessor.popSoundEvents();
        if (!newEvents.empty())
        {
            allSoundEvents_.insert (allSoundEvents_.end(), newEvents.begin(), newEvents.end());
            // Prune to keep max 1000 events
            if (allSoundEvents_.size() > 1000)
                allSoundEvents_.erase (allSoundEvents_.begin(),
                                       allSoundEvents_.begin() + 200);
            log.setSoundEvents (allSoundEvents_);
            if (soundDetectiveWindow != nullptr && soundDetectiveWindow->isVisible())
                soundDetectiveWindow->addEvents (newEvents);
        }
    }

    // Markers from REW sequencer runs (the processor owns the run)
    {
        const auto pending = audioProcessor.takePendingMarkers();
        for (const auto& m : pending)
            markerEvents_.push_back (LogComponent::MarkerEvent { m.timestampMs, m.text });
        if (! pending.empty())
            log.setMarkerEvents (markerEvents_);
    }

    // Pass pause events to log (trim those older than the visible window)
    {
        const float logDuration = audioProcessor.apvts.getRawParameterValue ("logDuration")->load();
        const juce::int64 nowAnalysis = juce::Time::currentTimeMillis() - audioProcessor.getPauseOffsetMs();
        const juce::int64 cutoff = nowAnalysis - static_cast<juce::int64> (logDuration * 1000.0f);
        pauseEvents_.erase (std::remove_if (pauseEvents_.begin(), pauseEvents_.end(),
            [cutoff] (const LogComponent::PauseEvent& e) { return e.startMs < cutoff; }),
            pauseEvents_.end());
        log.setPauseEvents (pauseEvents_);
        markerEvents_.erase (std::remove_if (markerEvents_.begin(), markerEvents_.end(),
            [cutoff] (const LogComponent::MarkerEvent& e) { return e.timestampMs < cutoff; }),
            markerEvents_.end());
        log.setMarkerEvents (markerEvents_);
    }

    // Auto-return to Real Time when file playback finishes
    if (fileMode && !audioProcessor.isFileModeActive())
    {
        fileMode = false;
        updateModeButtons();
    }
}


//==============================================================================
// NC / NR from the octave-band Leq over the log window (energy average of the
// per-entry band levels, like LAeq/LCeq). Recomputed only when a new log entry
// has arrived (8 Hz), not on every 30 Hz timer tick.
void SPLMeterAudioProcessorEditor::updateNoiseRatings (const std::vector<LogEntry>& logEntries)
{
    if (logEntries.empty())
    {
        noiseRatingLastTs_ = 0;
        noiserating::Bands none;
        none.fill (-200.0f);
        meter.setNoiseRatings ({}, {}, none);
        return;
    }
    const juce::int64 lastTs = logEntries.back().timestampMs;
    if (lastTs == noiseRatingLastTs_ && logEntries.size() == noiseRatingLastCount_)
        return;
    noiseRatingLastTs_    = lastTs;
    noiseRatingLastCount_ = logEntries.size();

    noiserating::RunningLeq acc;
    for (const auto& e : logEntries)
    {
        noiserating::Bands bands;
        std::copy (e.octDb.begin(), e.octDb.end(), bands.begin());
        acc.add (bands);
    }
    const auto leq = acc.leq();

    meter.setNoiseRatings (noiserating::computeNC (leq), noiserating::computeNR (leq), leq);
}
