// Projects saved under the plugin's former name, Lustre TX: every state in the given folder must load whole.
// Usage: EburklangLegacyStateTest <folder with the .xml files>. See docs/BRAND_MIGRATION.md.
#include "../Source/PluginProcessor.h"
#include <cstdio>

int main (int argc, char** argv)
{
    const juce::ScopedJuceInitialiser_GUI init;
    if (argc < 2) { std::printf ("usage: EburklangLegacyStateTest <folder>\n"); return 2; }
    int failed = 0;
    auto check = [&] (bool ok, const juce::String& what) { if (! ok) { ++failed; std::printf ("FAIL %s\n", what.toRawUTF8()); } };
    const auto files = juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1])).findChildFiles (juce::File::findFiles, false, "*.xml");
    check (files.size() == 5, "five saved states");
    for (const auto& file : files)
    {
        const auto saved = juce::parseXML (file);
        if (saved == nullptr) { check (false, file.getFileName()); continue; }
        juce::MemoryBlock data, again;
        juce::AudioProcessor::copyXmlToBinary (*saved, data);
        EburklangTXAudioProcessor p;
        check (p.restoreState (data.getData(), (int) data.getSize()), file.getFileName() + " is accepted");
        int count = 0;
        for (auto* base : p.getParameters())
            if (auto* parameter = dynamic_cast<juce::RangedAudioParameter*> (base))
                if (const auto* child = saved->getChildByAttribute ("id", parameter->paramID))
                {
                    ++count;
                    const double now = parameter->convertFrom0to1 (parameter->getValue()), then = child->getDoubleAttribute ("value");
                    check (std::abs (now - then) < 1.0e-3, file.getFileName() + ": " + parameter->paramID + " " + juce::String (now) + ", saved " + juce::String (then));
                }
        check (count == p.getParameters().size() - 1 && count == saved->getNumChildElements(), file.getFileName() + ": every parameter but Blend Law is in the state");
        check (p.apvts.getRawParameterValue (ParamIDs::blendLaw)->load() == 0.0f, file.getFileName() + ": Blend keeps the law it was saved with");
        p.getStateInformation (again);
        const auto xml = juce::AudioProcessor::getXmlFromBinary (again.getData(), (int) again.getSize());
        check (xml != nullptr && xml->getTagName() == saved->getTagName(), file.getFileName() + " is saved with the same root tag");
    }
    std::printf (failed ? "%d checks failed\n" : "all saved states load\n", failed);
    return failed ? 1 : 0;
}
