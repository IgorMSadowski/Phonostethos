#!/bin/bash
# Open the Flutter GUI on the laptop.
cd "$(dirname "$0")/../gui/phonostethos_gui" || exit 1
flutter run -d linux
