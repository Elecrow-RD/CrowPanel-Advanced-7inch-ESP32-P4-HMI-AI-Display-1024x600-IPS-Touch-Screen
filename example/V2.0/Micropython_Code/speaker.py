# MicroPython Version: Play "Twinkle Twinkle Little Star" (Smooth Edition)
# Board: CrowPanel Advanced 10.1" ESP32-P4
# Full-track continuous streaming, seamless note transitions

from machine import I2C, I2S, Pin
import lcd
import time
import math

def log_info(msg):
    print("[INFO]", msg)

def log_error(msg):
    print("[ERROR]", msg)

# ==================== Note Frequency Table ====================
NOTE_FREQ = {
    'C4': 262, 'D4': 294, 'E4': 330, 'F4': 349,
    'G4': 392, 'A4': 440, 'B4': 494,
    'C5': 523, 'D5': 587, 'E5': 659, 'F5': 698, 'G5': 784,
    'REST': 0,
}

# ==================== Twinkle Twinkle Little Star Melody ====================
MELODY = [
    ('C4', 1), ('C4', 1), ('G4', 1), ('G4', 1),
    ('A4', 1), ('A4', 1), ('G4', 2),
    ('F4', 1), ('F4', 1), ('E4', 1), ('E4', 1),
    ('D4', 1), ('D4', 1), ('C4', 2),
    ('G4', 1), ('G4', 1), ('F4', 1), ('F4', 1),
    ('E4', 1), ('E4', 1), ('D4', 2),
    ('G4', 1), ('G4', 1), ('F4', 1), ('F4', 1),
    ('E4', 1), ('E4', 1), ('D4', 2),
    ('C4', 1), ('C4', 1), ('G4', 1), ('G4', 1),
    ('A4', 1), ('A4', 1), ('G4', 2),
    ('F4', 1), ('F4', 1), ('E4', 1), ('E4', 1),
    ('D4', 1), ('D4', 1), ('C4', 2),
]

BEAT_DURATION = 0.25
SAMPLE_RATE = 16000
I2S_BUFFER_BYTES = 4096

AUDIO_GPIO_LRCLK = 21
AUDIO_GPIO_BCLK = 22
AUDIO_GPIO_SDATA = 23
AUDIO_GPIO_MCLK = 24
AUDIO_GPIO_CTRL = 30
ES8311_ADDRESS = 0x18

def write_codec(bus, registers):
    for register, value in registers:
        bus.writeto_mem(ES8311_ADDRESS, register, bytes((value,)))

def mute_codec(bus, mute):
    value = bus.readfrom_mem(ES8311_ADDRESS, 0x31, 1)[0]
    write_codec(bus, ((0x31, (value & 0x9F) | (0x60 if mute else 0)),))

def audio_init():
    return I2S(
        0,
        sck=Pin(AUDIO_GPIO_BCLK),
        ws=Pin(AUDIO_GPIO_LRCLK),
        sd=Pin(AUDIO_GPIO_SDATA),
        mck=Pin(AUDIO_GPIO_MCLK),
        mode=I2S.TX,
        bits=16,
        format=I2S.STEREO,
        rate=SAMPLE_RATE,
        ibuf=I2S_BUFFER_BYTES
    )

def configure_codec(bus):
    time.sleep_ms(100)
    write_codec(bus, (
        (0x44, 0x08), (0x44, 0x08), (0x01, 0x30), (0x02, 0x00),
        (0x03, 0x10), (0x16, 0x24), (0x04, 0x10), (0x05, 0x00),
        (0x0B, 0x00), (0x0C, 0x00), (0x10, 0x1F), (0x11, 0x7F),
        (0x00, 0x80),
    ))
    time.sleep_ms(5)
    reset = bus.readfrom_mem(ES8311_ADDRESS, 0x00, 1)[0]
    write_codec(bus, (
        (0x00, reset & 0xBF), (0x01, 0x3F), (0x02, 0x00),
        (0x03, 0x10), (0x04, 0x20), (0x05, 0x00), (0x06, 0xE3),
        (0x07, 0x00), (0x08, 0xFF), (0x09, 0x0C), (0x0A, 0x0C),
        (0x13, 0x10), (0x1B, 0x0A), (0x1C, 0x6A), (0x44, 0x58),
        (0x17, 0xBF), (0x0E, 0x02), (0x12, 0x00), (0x14, 0x1A),
        (0x0D, 0x01), (0x15, 0x40), (0x37, 0x08), (0x45, 0x00),
        (0x32, 0xB7),
    ))
    mute_codec(bus, True)

def render_note(frequency, beats):
    frames = int(beats * BEAT_DURATION * SAMPLE_RATE)
    pcm = bytearray(frames * 4)
    if frequency == 0:
        return pcm

    sound_frames = frames - SAMPLE_RATE // 50
    fade_frames = SAMPLE_RATE // 200
    phase_step = 2 * math.pi * frequency / SAMPLE_RATE
    for frame in range(sound_frames):
        gain = min(frame, sound_frames - 1 - frame, fade_frames) / fade_frames
        sample = int(9000 * gain * math.sin(phase_step * frame)) & 0xFFFF
        offset = frame * 4
        pcm[offset] = pcm[offset + 2] = sample & 0xFF
        pcm[offset + 1] = pcm[offset + 3] = sample >> 8
    return pcm

def main():
    log_info('"Twinkle Twinkle Little Star" Smooth Playback Edition - MicroPython')
    amplifier = Pin(AUDIO_GPIO_CTRL, Pin.OUT, value=1)
    bus = None
    tx_i2s = None
    codec_ready = False
    try:
        notes = {}
        for note, beats in MELODY:
            key = (note, beats)
            if key not in notes:
                notes[key] = render_note(NOTE_FREQ[note], beats)

        lcd.audio_power_init()
        time.sleep_ms(50)
        bus = I2C(0, sda=Pin(45), scl=Pin(46), freq=100000)
        tx_i2s = audio_init()
        configure_codec(bus)
        codec_ready = True
        amplifier.value(0)
        time.sleep_ms(120)
        mute_codec(bus, False)
        time.sleep_ms(20)
        log_info('Playing "Twinkle Twinkle Little Star"...')
        start = time.ticks_ms()
        for key in MELODY:
            pcm = notes[key]
            if tx_i2s.write(pcm) != len(pcm):
                raise OSError("Incomplete I2S write")
        time.sleep_ms(1000 * I2S_BUFFER_BYTES // (4 * SAMPLE_RATE) + 32)
        elapsed = time.ticks_diff(time.ticks_ms(), start) / 1000
        log_info(f"Playback complete in {elapsed:.2f} seconds")
    except Exception as e:
        log_error(f"Playback failed: {e}")
        raise
    finally:
        try:
            if codec_ready:
                mute_codec(bus, True)
        finally:
            amplifier.value(1)
            try:
                if tx_i2s is not None:
                    tx_i2s.deinit()
            finally:
                lcd.audio_power_deinit()

if __name__ == "__main__":
    main()
