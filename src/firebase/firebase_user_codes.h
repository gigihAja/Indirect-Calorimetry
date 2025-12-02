#pragma once
#include <Arduino.h>

// Cek ke Firestore: collection "userCodes", document = code.
// Jika dokumen ada dan punya field "name", outName akan diisi,
// dan fungsi mengembalikan true. Kalau tidak ada / error, return false.
bool firebase_lookupUserName(const String &code, String &outName);
