/* libfmod.dylib for the iOS port: the 31 FMOD functions the 469e executable imports (Cluster audio, M03), each failing
 * with FMOD_ERR_UNSUPPORTED. FMOD ships no iOS dylib (a static library under its own license), and the shipped ini
 * names ALAudio, so Cluster audio stays off; this library only lets dyld bind the 31 imports.
 *
 * 68 is FMOD_ERR_UNSUPPORTED by the executable's own table: FMOD_ErrorString (0x1001a614c) indexes 82 strings at
 * 0x1006815c8, and entry 68 is "A command issued was not supported by this object. ...".
 *
 * UClusterAudioSubsystem::InitSystem calls FMOD_System_Create(&this->System, 0x20210) first; when it fails it logs the
 * error and asserts that this->System is still NULL (appFailAssert at 0x1001af1ec), so FMOD_System_Create writes NULL to
 * its out-pointer. InitSystem then returns 0 and none of the other 30 is reached; they take no arguments here (the
 * caller's arguments are left alone, which the arm64 calling convention allows) and only return the error. */

#define FMOD_ERR_UNSUPPORTED 68

#ifdef UTSHIM_TEST
#define FMOD_EXPORT
#define FMODN(name) utt_##name
#else
#define FMOD_EXPORT __attribute__((visibility("default")))
#define FMODN(name) name
#endif

FMOD_EXPORT int FMODN(FMOD_System_Create)(void **system, unsigned int header_version)
{
    (void)header_version;
    if (system)
        *system = 0;
    return FMOD_ERR_UNSUPPORTED;
}

#define STUB(name) FMOD_EXPORT int FMODN(name)(void) { return FMOD_ERR_UNSUPPORTED; }
STUB(FMOD_ChannelGroup_SetMute)
STUB(FMOD_ChannelGroup_SetVolume)
STUB(FMOD_Channel_GetPosition)
STUB(FMOD_Channel_IsPlaying)
STUB(FMOD_Channel_SetLoopCount)
STUB(FMOD_Channel_SetPan)
STUB(FMOD_Channel_SetPaused)
STUB(FMOD_Channel_SetPitch)
STUB(FMOD_Channel_SetPosition)
STUB(FMOD_Channel_SetVolume)
STUB(FMOD_Channel_Stop)
STUB(FMOD_DSP_Release)
STUB(FMOD_Sound_GetDefaults)
STUB(FMOD_Sound_GetFormat)
STUB(FMOD_Sound_Release)
STUB(FMOD_System_Close)
STUB(FMOD_System_CreateChannelGroup)
STUB(FMOD_System_CreateSound)
STUB(FMOD_System_GetAdvancedSettings)
STUB(FMOD_System_GetDriver)
STUB(FMOD_System_GetDriverInfo)
STUB(FMOD_System_GetMasterChannelGroup)
STUB(FMOD_System_GetNumDrivers)
STUB(FMOD_System_GetVersion)
STUB(FMOD_System_Init)
STUB(FMOD_System_PlaySound)
STUB(FMOD_System_Release)
STUB(FMOD_System_Set3DSettings)
STUB(FMOD_System_SetAdvancedSettings)
STUB(FMOD_System_SetDriver)
