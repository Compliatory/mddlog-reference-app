# mddlog-reference-app

Application de référence de l'audit [mddlog](https://github.com/Compliatory/mddlog), pour
[mddlog#122](https://github.com/Compliatory/mddlog/issues/122) : une pompe à perfusion
**simulée**. Ce n'est pas un dispositif médical, et rien ici ne vaut certification, qualification
ou validation de production.

## Ce que contient le dépôt

| Fichier | Rôle |
| --- | --- |
| `src/Domain.cppm` | métier de la pompe ; seules des émissions courtes y concernent l'audit |
| `src/Trail.cppm` | vocabulaire d'audit et politique de refus, à un seul endroit |
| `src/Clock.cppm` | temps civil, sa fiabilité et le temps écoulé depuis le démarrage |
| `src/Pumpd.cpp` | point de composition : stockage, témoin, service, boucle de l'hôte |
| `scripts/scenarios.py` | scénarios réels : fichiers, témoin et lecteur sous des UID distincts |
| `scripts/measure-readability.py` | comparaison avec la base sans audit |

La base sans instrumentation est le commit
`6b7fcf6743004a9ce82c87441b9655d0bff101c6` ([PR 1](https://github.com/Compliatory/mddlog-reference-app/pull/1)).

## Politique de l'hôte

- Une action nouvelle (programmer, démarrer) n'a lieu que si sa demande est admise ; sinon elle
  est refusée (`AuditRefused`).
- L'arrêt n'est jamais bloqué par l'audit.
- Un résultat que la piste n'a pas pu admettre est compté ; aucune action nouvelle n'est permise
  avant son acquittement par l'opérateur.
- Au démarrage, l'acquittement est exigé sauf si la session précédente a laissé la preuve d'un
  arrêt complet, sans lacune ni enregistrement en attente (`--state`). Un arrêt brutal, un état
  perdu ou la première mise en service sont donc traités comme inconnus.
- L'admission n'est ni l'exécution ni la persistance durable.

## Construire et exécuter

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release --toolchain cmake/linux-clang21-libcxx.cmake
cmake --build build
ctest --test-dir build --output-on-failure
```

Les scénarios demandent Linux et root, pour séparer les UID du témoin, de l'écrivain, de la
rétention et du lecteur. Voir `.github/workflows/ci.yml`.

## Limites

- Pompe, moteur et horloge sont simulés ; le saut d'horloge est injecté par une commande.
- `--declare-qualified-fsync` est passé par les scénarios pour exercer l'ancrage : **aucune**
  pile de stockage n'a été qualifiée, et une machine hébergée de CI ne le permet pas.
- La coupure physique d'alimentation n'est **pas exercée** : un `SIGKILL` termine un processus,
  pas la pile de stockage.
- Le témoin est le service d'exemple de mddlog, sur la même machine que l'écrivain : la
  séparation n'est que celle des UID.

## Licence

[EUPL-1.2](LICENSE).
