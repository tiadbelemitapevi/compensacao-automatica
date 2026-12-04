# Pequeno patch no wrapper AU do JUCE: passa para o plugin o carimbo de tempo
# (sample time) que o host entrega em cada Render. O Logic não informa host time,
# e é esse carimbo que permite alinhar os canais em PFL na amostra.
import sys, pathlib

path = pathlib.Path(sys.argv[1]) / "modules/juce_audio_plugin_client/juce_audio_plugin_client_AU_1.mm"
src = path.read_text()

if "pflhost::renderSampleTime" in src:
    print("já aplicado"); sys.exit(0)

anchor_inc = '#include "AudioUnitSDK/MusicDeviceBase.h"\n'
decl = ('namespace pflhost\n{\n'
        '    extern thread_local double       renderSampleTime;\n'
        '    extern thread_local unsigned int renderTimeFlags;\n'
        '}\n')
assert src.count(anchor_inc) == 1, "include não encontrado"
src = src.replace(anchor_inc, anchor_inc + decl)

anchor_render = "        lastTimeStamp = inTimeStamp;\n\n        // prepare buffers"
assert src.count(anchor_render) == 1, "Render não encontrado"
src = src.replace(anchor_render,
    "        lastTimeStamp = inTimeStamp;\n"
    "        pflhost::renderSampleTime = inTimeStamp.mSampleTime;\n"
    "        pflhost::renderTimeFlags  = inTimeStamp.mFlags;\n\n"
    "        // prepare buffers")

path.write_text(src)
print("patch aplicado em", path)
