// Draws the plugin's panel to an image without a host, and checks its layout.
//   EburklangPanel out.png|out.jpg [scale, 0.5 .. 3] [drawer]    "drawer": with the Harmonics drawer open
//   EburklangPanel test                                          the drawer opens beneath the panel (ctest panel.drawer)
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include <cstdio>

static int fails = 0;
static void check (bool ok, const juce::String& what)
{
    std::printf ("  %-90s %s\n", what.toRawUTF8(), ok ? "ok" : "FAIL");
    fails += ! ok;
}

static HarmonicsDrawer& drawerOf (juce::AudioProcessorEditor& ed)
{
    for (auto* c : ed.getChildren()) if (auto* d = dynamic_cast<HarmonicsDrawer*> (c)) return *d;
    std::printf ("no drawer\n"); std::exit (1);
}

// A click on the middle of the drawer's tab
static void clickTab (HarmonicsDrawer& d)
{
    const juce::Point<float> at ((float) d.getWidth() * 0.5f, HarmonicsDrawer::kTabH * 0.5f);
    const auto now = juce::Time::getCurrentTime();
    if (d.hitTest ((int) at.x, (int) at.y))
        d.mouseUp ({ juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::leftButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &d, &d, now, at, now, 1, false });
}

// Where everything except the drawer (and JUCE's own resize corner and tooltips) is in the window
static std::vector<juce::Rectangle<int>> controls (juce::AudioProcessorEditor& ed)
{
    std::vector<juce::Rectangle<int>> r;
    for (auto* c : ed.getChildren())
        if (c->isVisible() && c != &drawerOf (ed) && dynamic_cast<juce::ResizableCornerComponent*> (c) == nullptr && dynamic_cast<juce::TooltipWindow*> (c) == nullptr)
            r.push_back (ed.getLocalArea (c, c->getLocalBounds()));
    return r;
}

// The drawer's tab in the window
static juce::Rectangle<int> tabOf (juce::AudioProcessorEditor& ed)
{
    auto& d = drawerOf (ed);
    return ed.getLocalArea (&d, juce::Rectangle<int> ((d.getWidth() - HarmonicsDrawer::kTabW) / 2, 0, HarmonicsDrawer::kTabW, HarmonicsDrawer::kTabH));
}

// The loudness table in the drawer shows what the processor measured; its button empties both sides
static void table()
{
    EburklangTXAudioProcessor proc;
    proc.analysisOpen = true;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditorAndMakeActive());
    auto& t = drawerOf (*ed).getLoudness();
    auto& spectrum = drawerOf (*ed).getView();
    using V = LoudnessView;
    t.updateNow();
    bool dashes = true; for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) dashes &= t.text (r, c) == V::nothing();
    check (dashes, "loudness table: dashes before there is any sound");

    juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer midi; int k = 0;
    auto play = [&] (int blocks) { for (; blocks > 0; --blocks) { for (int i = 0; i < 512; ++i, ++k) for (int c = 0; c < 2; ++c) b.setSample (c, i, 0.3f * (float) std::sin (k * 0.06)); proc.processBlock (b, midi); } };
    auto set = [&] (const char* id, float v) { auto* p = proc.apvts.getParameter (id); p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    set (ParamIDs::autoGain, 0.0f); set (ParamIDs::output, 1.5f);
    play (300); t.updateNow();
    const auto r = proc.loudness();
    check (t.text (0, V::integrated) == juce::String (r.in.integrated, 2) && t.text (1, V::truePeak) == juce::String (r.out.truePeak, 2)
           && t.text (1, V::peakToLoudness) == juce::String (r.out.peakToLoudness(), 2), "it shows the measured values (" + t.text (0, 0) + " -> " + t.text (1, 0) + " LUFS, change " + t.text (2, 0) + ")");
    bool adds = true;
    for (int c = 0; c < 3; ++c) adds &= std::abs (t.text (2, c).getFloatValue() - (t.text (1, c).getFloatValue() - t.text (0, c).getFloatValue())) < 0.0011f;
    check (adds && t.text (2, 0).startsWithChar ('+'), "the change is the difference of the two numbers shown, with its sign");
    const auto area = ed->getLocalArea (&t, t.getLocalBounds());
    check (t.isVisible() && ! area.intersects (ed->getLocalArea (&spectrum, spectrum.getLocalBounds())) && ed->getLocalBounds().expanded (1).contains (area), "it is beside the spectrum, inside the window");
    t.getReset().onClick(); t.updateNow();
    check (t.text (0, 0) == V::nothing() && t.text (1, 1) == V::nothing(), "its button empties input and output at once");
    play (300); t.updateNow();
    check (t.text (0, 0) != V::nothing() && t.text (1, 0) != V::nothing(), "and measuring goes on");
    clickTab (drawerOf (*ed));
    check (! t.isVisible(), "closed with the drawer");
    play (100); t.updateNow();
    check (proc.loudness().in.integrated > -60, "it is measured with the drawer closed too");
    proc.editorBeingDeleted (ed.get());
}

static int test()
{
    table();
    EburklangTXAudioProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    for (float scale : { 0.6f, 1.0f, 1.37f, 2.0f })
    {
        const auto at = juce::String (juce::roundToInt (scale * 100)) + " %: ";
        proc.uiScale = scale;
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditorAndMakeActive());
        const auto closed = ed->getLocalBounds();
        const auto before = controls (*ed);
        auto& view = drawerOf (*ed).getView();

        check (closed.getWidth() == juce::roundToInt (1100 * scale), at + "the window opens at the stored size");
        const auto tabBefore = tabOf (*ed);
        clickTab (drawerOf (*ed));
        const auto open = ed->getLocalBounds();
        const auto shown = ed->getLocalArea (&view, view.getLocalBounds());
        check (open.getWidth() == closed.getWidth() && open.getHeight() > closed.getHeight() * 1.4,
               at + "opening makes the window taller, not wider (" + closed.toString() + " -> " + open.toString() + ")");
        check (view.isShowing() == ed->isShowing() && shown.getY() >= closed.getBottom() && open.expanded (0, 1).contains (shown), at + "the spectrum is beneath the panel and inside the window");
        bool clear = true; for (auto& r : before) clear &= ! r.intersects (shown);
        check (clear && controls (*ed) == before, at + "no control is covered or moved");
        check (proc.analysisOpen.load(), at + "the analysis runs while it is open");

        // The tab stays where it was clicked, on the panel: whoever could open the drawer can close it, even if the
        // screen ends below the panel. And if the host gives less height than asked for, only the drawer is cut off.
        const auto tab = tabOf (*ed);
        check (tab == tabBefore && tab.getBottom() <= closed.getBottom() + 1 && tab.getHeight() >= 10, at + "the tab stays where it was, on the panel (" + tab.toString() + ")");
        for (int room : { closed.getHeight(), closed.getHeight() + 40 })
        {
            ed->setSize (open.getWidth(), room);
            bool there = ed->getLocalBounds().expanded (0, 1).contains (tabOf (*ed)) && controls (*ed) == before;
            clickTab (drawerOf (*ed));
            there &= ed->getLocalBounds() == closed && ! drawerOf (*ed).isOpen();
            clickTab (drawerOf (*ed));
            check (there && ed->getLocalBounds() == open, at + "with " + juce::String (room - closed.getHeight()) + " of " + juce::String (open.getHeight() - closed.getHeight()) + " points for it, the tab closes it and opens it again");
        }
        // Display scales, as a host passes them on to a plugin in its window: the picture grows as a whole, and the
        // tab is found where it is drawn.
        {
            juce::Component window;
            window.setSize (5000, 3000);
            window.setVisible (true);
            window.addAndMakeVisible (*ed);
            for (float display : { 1.25f, 1.5f, 2.0f })
            {
                ed->setScaleFactor (display);
                auto is = [&] (juce::Rectangle<int> size)
                {
                    const auto seen = ed->getBoundsInParent();
                    const auto middle = (tabOf (*ed).toFloat().getCentre() * display).roundToInt();
                    return ed->getLocalBounds() == size && std::abs (seen.getWidth() - size.getWidth() * display) <= 2 && std::abs (seen.getHeight() - size.getHeight() * display) <= 2
                        && window.getComponentAt (middle) == &drawerOf (*ed);
                };
                bool same = is (open);
                clickTab (drawerOf (*ed)); same &= is (closed);
                clickTab (drawerOf (*ed)); same &= is (open);
                check (same, at + "display scale " + juce::String (display, 2) + ": opens and closes, the tab is where it is drawn");
            }
            ed->setScaleFactor (1.0f);
            window.removeChildComponent (ed.get());
        }
        const auto* limits = ed->getConstrainer();
        check (std::abs (limits->getFixedAspectRatio() * open.getHeight() - open.getWidth()) < 2.0
               && open.getHeight() <= limits->getMaximumHeight() && open.getHeight() >= limits->getMinimumHeight(), at + "the host may keep this size and scale it");

        // as a host does when the window's edge is dragged, and back
        const int w = juce::jlimit (limits->getMinimumWidth(), limits->getMaximumWidth(), juce::roundToInt (open.getWidth() * 1.1));
        ed->setSize (w, juce::roundToInt (w / limits->getFixedAspectRatio()));
        check (ed->getLocalArea (&view, view.getLocalBounds()).getBottom() <= ed->getHeight() + 1, at + "it scales with the window");
        ed->setSize (open.getWidth(), open.getHeight());

        proc.editorBeingDeleted (ed.get()); ed.reset();
        ed.reset (proc.createEditorAndMakeActive());
        check (ed->getLocalBounds() == open && drawerOf (*ed).isOpen(), at + "a window opened again is the same");
        clickTab (drawerOf (*ed));
        check (ed->getLocalBounds() == closed && controls (*ed) == before && ! proc.analysisOpen.load(), at + "closing brings back the old size");
        proc.editorBeingDeleted (ed.get()); ed.reset();
    }
    std::printf (fails ? "FAIL (%d)\n" : "PASS\n", fails);
    return fails ? 1 : 0;
}

int main (int argc, char** argv)
{
    if (argc < 2) return 2;
    juce::ScopedJuceInitialiser_GUI init;
    if (juce::String (argv[1]) == "test") return test();
    EburklangTXAudioProcessor proc;
    proc.setPlayConfigDetails (2, 2, 48000.0, 512);
    proc.prepareToPlay (48000.0, 512);
    auto set = [&] (const char* id, float v) { auto* p = proc.apvts.getParameter (id); p->setValueNotifyingHost (p->convertTo0to1 (v)); };
    set (ParamIDs::redOn, 1.0f);
    set (ParamIDs::blueOn, 1.0f);
    set (ParamIDs::red, 18.0f);
    set (ParamIDs::blue, 22.0f);
    const bool drawer = argc > 3 && juce::String (argv[3]) == "drawer";
    proc.analysisOpen = drawer;
    std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditorAndMakeActive());
    if (drawer)   // something to show: decaying harmonics of a low note
    {
        juce::AudioBuffer<float> b (2, 512); juce::MidiBuffer midi;
        for (int k = 0; k < 80; ++k)
        {
            for (int i = 0; i < 512; ++i)
            {
                double s = 0; for (int h = 1; h < 60; ++h) s += std::sin (juce::MathConstants<double>::twoPi * 55.0 * h * (k * 512 + i) / 48000.0) / h;
                for (int c = 0; c < 2; ++c) b.setSample (c, i, 0.25f * (float) s);
            }
            proc.processBlock (b, midi);
        }
        drawerOf (*ed).getView().updateNow();
        drawerOf (*ed).getLoudness().updateNow();
    }
    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
    const float scale = argc > 2 ? juce::jlimit (0.5f, 3.0f, juce::String (argv[2]).getFloatValue()) : 2.0f;
    const auto image = ed->createComponentSnapshot (ed->getLocalBounds(), true, scale);
    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1]));
    file.deleteFile();
    bool ok = false;
    {
        juce::FileOutputStream os (file);
        juce::JPEGImageFormat jpg; jpg.setQuality (0.6f);
        juce::PNGImageFormat png;
        juce::ImageFileFormat& format = file.hasFileExtension ("jpg") ? (juce::ImageFileFormat&) jpg : png;
        ok = os.openedOk() && format.writeImageToStream (image, os);
    }
    ed.reset();
    return ok ? 0 : 1;
}
