/*
 * Wrong-identity fake shared object used by the Dart loader rejection tests.
 *
 * It claims ABI major 1 (so the version probe alone cannot catch it) but its
 * qwi_abi_library_id() is not "quirewise_image_sdk".  A binding that gates on
 * identity must reject it before resolving any structure-taking entry point.
 */
#if defined(_WIN32)
#  define FAKE_EXPORT __declspec(dllexport)
#else
#  define FAKE_EXPORT __attribute__((visibility("default")))
#endif

FAKE_EXPORT unsigned int qwi_abi_version(void)
{
    return 1u;
}

FAKE_EXPORT const char *qwi_abi_library_id(void)
{
    return "not_quirewise_image_sdk";
}

FAKE_EXPORT const char *qwi_version_string(void)
{
    return "0.1.0-wrong-identity";
}
