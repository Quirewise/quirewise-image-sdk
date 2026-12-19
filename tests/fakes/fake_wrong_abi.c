/*
 * Wrong-ABI fake shared object used by the Dart loader rejection tests.
 *
 * It exports enough of the qwi_* identity surface to look like a real image
 * SDK at first glance, but reports ABI major 99.  A binding must reject it
 * from qwi_abi_version() alone; it must never fall back to another library
 * or continue resolving structure-taking entry points.
 */
#if defined(_WIN32)
#  define FAKE_EXPORT __declspec(dllexport)
#else
#  define FAKE_EXPORT __attribute__((visibility("default")))
#endif

FAKE_EXPORT unsigned int qwi_abi_version(void)
{
    return 99u;
}

FAKE_EXPORT const char *qwi_abi_library_id(void)
{
    return "quirewise_image_sdk";
}

FAKE_EXPORT const char *qwi_version_string(void)
{
    return "0.99.0-fake";
}
