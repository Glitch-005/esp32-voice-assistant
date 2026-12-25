idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_timer json
             audio wakeword gemini_live tools appointments setup_web board net improv settings leds storage conversations diag prompts selftest battery voicepack clock ota dsp intercom captive transcripts media oled
)
