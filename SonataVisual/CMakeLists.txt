vl_product(SonataVisual "Sonata Visual" ${V_SonataVisual} SonataVisual SOURCES Source/App.cpp Source/Library.cpp Source/Tags.cpp Source/Lyrics.cpp Source/Decoders.cpp Source/Mixer.cpp Source/Player.cpp
  LIBS updates tp_miniaudio tp_vorbis tp_opusfile tp_taglib winsqlite3 mfplat mfreadwrite mfuuid propsys)
