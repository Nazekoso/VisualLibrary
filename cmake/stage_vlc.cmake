# Copies only the part of the official LGPL libVLC package that plays local video files.
# Left out: network access, discs, streaming output, encoders (x264 is GPL), scripting, service discovery, visualisers,
# and the modules whose own text says GPL (dolby_surround_decoder, headphone_channel_mixer, remoteosd).
set(stamp "${DST}/plugins/.staged-3.0.24-2")
if(EXISTS "${stamp}")
  return()
endif()
file(REMOVE_RECURSE "${DST}/plugins")
file(COPY "${SRC}/libvlc.dll" "${SRC}/libvlccore.dll" DESTINATION "${DST}")
foreach(d audio_filter audio_mixer audio_output codec d3d11 d3d9 demux meta_engine packetizer spu stream_filter text_renderer video_chroma video_filter video_output)
  file(COPY "${SRC}/plugins/${d}" DESTINATION "${DST}/plugins")
endforeach()
file(COPY "${SRC}/plugins/access/libfilesystem_plugin.dll" "${SRC}/plugins/access/libattachment_plugin.dll" "${SRC}/plugins/access/libidummy_plugin.dll" DESTINATION "${DST}/plugins/access")
file(COPY "${SRC}/plugins/misc/libxml_plugin.dll" DESTINATION "${DST}/plugins/misc")
foreach(x codec/libx264 codec/libx26410b codec/libx265 codec/libqsv codec/libtwolame codec/libfluidsynth codec/libcrystalhd codec/libaom codec/libzvbi codec/libddummy codec/libedummy
    video_filter/libpostproc demux/libplaylist demux/libsid demux/libgme demux/libmod demux/libadaptive
    audio_filter/libdolby_surround_decoder audio_filter/libheadphone_channel_mixer spu/libremoteosd
    video_output/libcaca video_output/libyuv video_output/libvdummy)
  file(GLOB f "${DST}/plugins/${x}_plugin.dll")
  if(f)
    file(REMOVE ${f})
  endif()
endforeach()
file(WRITE "${stamp}" "ok")
