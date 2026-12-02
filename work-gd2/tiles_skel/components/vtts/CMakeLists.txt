# Component vtts (Apache-2.0) — port tu trungtypo-png/eFlower lib/vtts (EchoPoint/vtts v0.13.0)
# Cho ESP32-S31 / ESP-IDF v6.1, chi build front-end tieng Viet + tieng Anh.

idf_component_register(
    SRCS "src/port/vtts_port_s31.c"
         "src/port/vtts_par_freertos.c"
         "src/port/vtts_port_s3.c"
         "src/vtts_model.c"
         "src/vtts_lex.c"
         "src/vtts_runtime.c"
         "src/vtts_synth.c"
         "src/vtts_text.c"
         "src/vtts_text_en.c"
         "src/vtts_text_lt.c"
         "src/vtts_kernels_ref.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES freertos esp_timer esp_hw_support log
    WHOLE_ARCHIVE
)

# Giu co toi uu va cac macro cau hinh giong library.json cua EchoPoint/eFlower.
# WHOLE_ARCHIVE o tren bao dam kernel manh (vtts_port_s31.c, vtts_par_freertos.c)
# thang cac ham weak trong vtts_kernels_ref.c.
component_compile_options(-w -O2 -fno-math-errno)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    VTTS_BLOCK=64
    VTTS_HEAD_BLOCK=16
    VTTS_STREAM_STEP=64
    VTTS_ENABLE_AR=0
    VTTS_ENABLE_DA=0
    VTTS_ENABLE_DE=0
    VTTS_ENABLE_EL=0
    VTTS_ENABLE_ES=0
    VTTS_ENABLE_FI=0
    VTTS_ENABLE_FR=0
    VTTS_ENABLE_HI=0
    VTTS_ENABLE_ID=0
    VTTS_ENABLE_IT=0
    VTTS_ENABLE_JA=0
    VTTS_ENABLE_KM=0
    VTTS_ENABLE_KO=0
    VTTS_ENABLE_LO=0
    VTTS_ENABLE_MS=0
    VTTS_ENABLE_MY=0
    VTTS_ENABLE_NL=0
    VTTS_ENABLE_NO=0
    VTTS_ENABLE_PL=0
    VTTS_ENABLE_PT=0
    VTTS_ENABLE_RU=0
    VTTS_ENABLE_SV=0
    VTTS_ENABLE_SW=0
    VTTS_ENABLE_TH=0
    VTTS_ENABLE_TL=0
    VTTS_ENABLE_TR=0
    VTTS_ENABLE_ZH=0
)
