#!/bin/sh
# Run the private Dart tests against the real Flutter package.
set -eu
TEST_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$TEST_DIR/../../AutomatedGUI"
exec flutter test protocol_test.dart
