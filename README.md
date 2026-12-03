# mddlog-reference-app

Application de référence de l'audit [mddlog](https://github.com/Compliatory/mddlog), pour
[mddlog#122](https://github.com/Compliatory/mddlog/issues/122) : une pompe à perfusion
**simulée**. Ce n'est pas un dispositif médical, et rien ici ne vaut certification, qualification
ou validation de production.

Ce commit est la **base avant instrumentation** : le métier de la pompe, sans audit. Elle sert à
mesurer ce que l'instrumentation ajoute au code métier.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release --toolchain cmake/linux-clang21-libcxx.cmake
cmake --build build
ctest --test-dir build --output-on-failure
```

## Licence

[EUPL-1.2](LICENSE).
