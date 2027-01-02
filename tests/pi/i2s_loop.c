// Checks sound on the header's I2S pins, with dtoverlay=googlevoicehat-soundcard in config.txt.
// xcrun clang -O2 tests/pi/i2s_loop.c -framework AudioToolbox -framework CoreAudio -framework CoreFoundation -o i2s_loop
//
// ./i2s_loop play     Plays silence and measures the sample rate against the clock of the CPU. Needs no wire.
// ./i2s_loop          Plays noise, records it at the same time and compares every sample. Connect only GPIO21 to
//                     GPIO20 (pins 40 and 38). Run it in Terminal on the Pi's desktop: macOS asks once whether
//                     Terminal may use the microphone, and records silence without that.
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { kRate = 48000, kSeconds = 10, kFrames = kRate * (kSeconds + 1), kLongestDelay = 4096 };
static float *heard;
static double first = -1;
static long last, gaps;

// A different value for each sample, exact in 24 bits and not loud
static float noise(long frame, int side) {
    return (float)((int32_t)((uint32_t)(frame * 2 + side + 1) * 2654435761u) >> 11) / 8388608.0f;
}

static OSStatus turn(AudioObjectID device, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inTime,
                     AudioBufferList *out, const AudioTimeStamp *outTime, void *context) {
    (void)device; (void)now; (void)context;
    if (first < 0) { first = inTime->mSampleTime; last = 0; }
    float *to = out->mBuffers[0].mData;
    const long play = (long)(outTime->mSampleTime - first), listen = (long)(inTime->mSampleTime - first);
    for (long i = 0; i < out->mBuffers[0].mDataByteSize / 8; i++)
        for (int side = 0; side < 2; side++) to[i * 2 + side] = noise(play + i, side);
    const float *from = in->mBuffers[0].mData;
    const long count = in->mBuffers[0].mDataByteSize / 8;
    gaps += listen != last;
    last = listen + count;
    for (long i = 0; i < count; i++)
        if (listen + i >= 0 && listen + i < kFrames)
            for (int side = 0; side < 2; side++) heard[(listen + i) * 2 + side] = from[i * 2 + side];
    return 0;
}

static AudioObjectPropertyAddress at(AudioObjectPropertySelector what, AudioObjectPropertyScope scope) {
    return (AudioObjectPropertyAddress){what, scope, kAudioObjectPropertyElementMain};
}

static AudioObjectID find(CFStringRef wanted) {
    AudioObjectPropertyAddress list = at(kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal);
    AudioObjectID devices[64];
    UInt32 size = sizeof devices;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &list, 0, NULL, &size, devices)) return 0;
    for (UInt32 i = 0; i < size / sizeof *devices; i++) {
        AudioObjectPropertyAddress property = at(kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal);
        CFStringRef name = NULL;
        UInt32 bytes = sizeof name;
        if (AudioObjectGetPropertyData(devices[i], &property, 0, NULL, &bytes, &name) || !name) continue;
        const bool found = CFStringFind(name, wanted, 0).location != kCFNotFound;
        CFRelease(name);
        if (found) return devices[i];
    }
    return 0;
}

static double next = -1;
static long jumps, overloads;

static OSStatus silence(void *context, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus,
                        UInt32 frames, AudioBufferList *out) {
    (void)context; (void)bus;
    if (next >= 0) jumps += time->mSampleTime != next;
    next = time->mSampleTime + frames;
    for (UInt32 i = 0; i < out->mNumberBuffers; i++) memset(out->mBuffers[i].mData, 0, out->mBuffers[i].mDataByteSize);
    *flags |= kAudioUnitRenderAction_OutputIsSilence;
    return 0;
}

static OSStatus overload(AudioObjectID device, UInt32 count, const AudioObjectPropertyAddress *what, void *context) {
    (void)device; (void)count; (void)what; (void)context;
    __atomic_fetch_add(&overloads, 1, __ATOMIC_RELAXED);
    return 0;
}

// Through the output unit, which leaves the input alone, so macOS doesn't ask for the microphone.
static int play(AudioObjectID device) {
    AudioObjectPropertyAddress rate = at(kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal);
    AudioObjectPropertyAddress late = at(kAudioDeviceProcessorOverload, kAudioObjectPropertyScopeGlobal);
    Float64 hz = 0;
    UInt32 size = sizeof hz;
    if (AudioObjectGetPropertyData(device, &rate, 0, NULL, &size, &hz)) return puts("FAIL no sample rate"), 1;
    const AudioComponentDescription kind = {kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple, 0, 0};
    const AURenderCallbackStruct callback = {silence, NULL};
    AudioUnit unit = NULL;
    AudioTimeStamp from = {.mFlags = kAudioTimeStampSampleTimeValid | kAudioTimeStampHostTimeValid}, to = from;
    OSStatus error = AudioComponentInstanceNew(AudioComponentFindNext(NULL, &kind), &unit);
    if (!error) error = AudioUnitSetProperty(unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &device, sizeof device);
    if (!error) error = AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback, sizeof callback);
    if (!error) error = AudioUnitInitialize(unit);
    AudioObjectAddPropertyListener(device, &late, overload, NULL);
    if (!error) error = AudioOutputUnitStart(unit);
    if (!error) {
        sleep(2);
        error = AudioDeviceGetCurrentTime(device, &from);
        sleep(kSeconds);
        if (!error) error = AudioDeviceGetCurrentTime(device, &to);
        AudioOutputUnitStop(unit);
    }
    AudioObjectRemovePropertyListener(device, &late, overload, NULL);
    if (unit) AudioComponentInstanceDispose(unit);
    if (error) return printf("FAIL cannot play: %d\n", (int)error), 1;
    mach_timebase_info_data_t base;
    mach_timebase_info(&base);
    const double seconds = (double)(to.mHostTime - from.mHostTime) * base.numer / base.denom / 1e9;
    const double measured = seconds > 0 ? (to.mSampleTime - from.mSampleTime) / seconds : 0;
    // The two crystals differ by far less than this.
    const bool good = fabs(measured / hz - 1) < 300e-6 && !jumps && !overloads;
    printf("%s %.0f Hz: measured %.2f Hz (%+.0f ppm) over %.1f s, %ld jumps, %ld overloads\n",
           good ? "PASS" : "FAIL", hz, measured, (measured / hz - 1) * 1e6, seconds, jumps, overloads);
    return !good;
}

int main(int argc, char **argv) {
    const bool playing = argc > 1 && !strcmp(argv[1], "play");
    if (argc > 1 + 2 * playing) return puts("i2s_loop [play [device]]"), 2;
    const char *name = argc > 2 ? argv[2] : "Google voiceHAT";
    CFStringRef wanted = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
    const AudioObjectID device = wanted ? find(wanted) : 0;
    if (!device) return printf("FAIL macOS has no sound device named %s\n", name), 1;
    if (playing) return play(device);
    heard = calloc(kFrames * 2, sizeof *heard);
    if (!heard) return 1;
    // Only full volume leaves the samples as they are.
    AudioObjectPropertyAddress volume = at(kAudioDevicePropertyVolumeScalar, kAudioDevicePropertyScopeOutput);
    AudioObjectPropertyAddress mute = at(kAudioDevicePropertyMute, kAudioDevicePropertyScopeOutput);
    Float32 level = 1, full = 1;
    UInt32 muted = 0, off = 0, size = sizeof level;
    if (AudioObjectGetPropertyData(device, &volume, 0, NULL, &size, &level) ||
        (size = sizeof muted, AudioObjectGetPropertyData(device, &mute, 0, NULL, &size, &muted)) ||
        AudioObjectSetPropertyData(device, &volume, 0, NULL, sizeof full, &full) ||
        AudioObjectSetPropertyData(device, &mute, 0, NULL, sizeof off, &off))
        return puts("FAIL cannot set the volume"), 1;
    usleep(200000);
    AudioDeviceIOProcID io = NULL;
    OSStatus error = AudioDeviceCreateIOProcID(device, turn, NULL, &io);
    if (!error) error = AudioDeviceStart(device, io);
    if (!error) sleep(kSeconds);
    if (io) {
        AudioDeviceStop(device, io);
        AudioDeviceDestroyIOProcID(device, io);
    }
    AudioObjectSetPropertyData(device, &volume, 0, NULL, sizeof level, &level);
    AudioObjectSetPropertyData(device, &mute, 0, NULL, sizeof muted, &muted);
    if (error) return printf("FAIL cannot start: %d\n", (int)error), 1;

    // From the first second on, everything has to arrive with the same delay.
    long delay = 0, silent = 0, wrong = 0, end = last < kFrames ? last : kFrames;
    const long from = kRate + kLongestDelay;
    if (end < 5 * kRate) return printf("FAIL recorded only %ld frames\n", end), 1;
    while (delay < kLongestDelay && (heard[from * 2] != noise(from - delay, 0) || heard[from * 2 + 1] != noise(from - delay, 1))) delay++;
    for (long i = from; i < end; i++) silent += !heard[i * 2] && !heard[i * 2 + 1];
    if (silent == end - from) return puts("FAIL recorded silence: check the wire and the microphone permission"), 1;
    if (delay == kLongestDelay) return puts("FAIL the recording is not what was played"), 1;
    for (long i = from; i < end; i++) wrong += heard[i * 2] != noise(i - delay, 0) || heard[i * 2 + 1] != noise(i - delay, 1);
    printf("%s %ld frames, %ld wrong, %ld gaps, delay %ld frames\n", wrong || gaps ? "FAIL" : "PASS", end - from, wrong, gaps, delay);
    return wrong || gaps;
}
