# PhonoStethos — private project materials

`../PhonoStethos_Code` is the system source folder for delivery. Everything used for study, diagrams, testing and historical reference is collected here.

- `Drawio/`: editable design and implementation diagrams.
- `Documentation/`: study checklist, project guides and alignment material.
- `Test Folder/`: hardware and system tests, including the original automated backend and GUI checks.
- `Archive/`: prior classroom examples, backups, legacy folders and old generated binaries/caches. These are retained for reference and can be rebuilt from source where appropriate.

## Run the automated tests from the project root

```sh
cmake -S PhonoStethos_Code/app -B PhonoStethos_Code/app/build-host -DBUILD_TESTING=ON
cmake --build PhonoStethos_Code/app/build-host --parallel
ctest --test-dir PhonoStethos_Code/app/build-host --output-on-failure
```

The full native server suite requires ALSA, FFTW3f, libsndfile and libudev development packages. To run the four pure C++ tests without these libraries, add `-DPHONO_BUILD_SERVER=OFF` to CMake.

For Raspberry Pi diagnostics, run `make -C "PhonoStethos_Materials/Test Folder/HardwareTests"` and `make -C "PhonoStethos_Materials/Test Folder/SystemTests"`. For the GUI protocol tests, obtain Flutter dependencies in the GUI source directory and run `sh "PhonoStethos_Materials/Test Folder/SystemTests/GUI/run.sh"` from the project root.
