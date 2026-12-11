/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#ifdef __APPLE__
/* Match both a service instance and the opened BSD device number. Stable USB
 * strings alone are insufficient when a path is recycled during hotplug. */
static guint64 serial_instance(const char *device, dev_t *number)
{
    io_iterator_t iterator = 0; guint64 found = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching(kIOSerialBSDServiceValue), &iterator) != KERN_SUCCESS) return 0;
    io_object_t service;
    while ((service = IOIteratorNext(iterator))) {
        CFTypeRef property = IORegistryEntryCreateCFProperty(service, CFSTR(kIOCalloutDeviceKey), NULL, 0);
        char path[1024] = {0};
        if (property && CFGetTypeID(property) == CFStringGetTypeID())
            CFStringGetCString(property, path, sizeof path, kCFStringEncodingUTF8);
        if (property) CFRelease(property);
        struct stat info;
        if (!strcmp(device, path) && !stat(path, &info) && S_ISCHR(info.st_mode)) {
            if (IORegistryEntryGetRegistryEntryID(service, &found) == KERN_SUCCESS) *number = info.st_rdev;
            else found = 0;
        }
        IOObjectRelease(service); if (found) break;
    }
    IOObjectRelease(iterator); return found;
}
#endif
