#pragma once
#include <Arduino.h>

// AT*GET=url[,path] - download a file from the internet (HTTP/HTTPS) to the card.
namespace Download {
bool get(const String& url, String path, Print& out);
}
