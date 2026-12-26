// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QByteArray>

namespace SagaEditor::TestArchives
{
// Readme.txt, A/Boat.obj and B/Boat.OBJ. The two triangles have different vertices.
inline QByteArray TwoBoats()
{
    return QByteArray::fromBase64(
        "UEsDBBQAAAAIAAAAIQCGphA2BwAAAAUAAAAKAAAAUmVhZG1lLnR4dMtIzcnJBwBQSwMEFAAAAAgAAAAhAEP5bioYAAAAIAAAAA"
        "oAAABBL0JvYXQub2JqK1MwAEGuMgVDKG0AYnGlKRgqGCkYcwEAUEsDBBQAAAAIAAAAIQADVBYTGgAAACAAAAAKAAAAQi9Cb2F0"
        "Lk9CSitTMABBrjIFIyhtoGCoYMCVpmCoYKRgzAUAUEsBAhQAFAAAAAgAAAAhAIamEDYHAAAABQAAAAoAAAAAAAAAAAAAAIABAA"
        "AAAFJlYWRtZS50eHRQSwECFAAUAAAACAAAACEAQ/luKhgAAAAgAAAACgAAAAAAAAAAAAAAgAEvAAAAQS9Cb2F0Lm9ialBLAQIU"
        "ABQAAAAIAAAAIQADVBYTGgAAACAAAAAKAAAAAAAAAAAAAACAAW8AAABCL0JvYXQuT0JKUEsFBgAAAAADAAMAqAAAALEAAAAAAA"
        "==");
}

// RAR5, Models/Plane.obj with a triangle after 80 comment lines.
inline QByteArray Plane()
{
    return QByteArray::fromBase64(
        "UmFyIRoHAQDz4YLrCwEFBwAGAQGAgIAAESlgZCACArwABIAOIKT/JVOAAwAQTW9kZWxzL1BsYW5lLm9iasOgOSRFQvhQM52ivA"
        "0C/FSqxcnIPCjfrwK0wx6G6G17kGU20EeRYy0EndBU5TJn8juA7x2v343qoqAiwB13VlEDBQQA");
}
} // namespace SagaEditor::TestArchives
