# Installation et utilisation de cbash

## 1. Paquets RPM (x86_64)

Le pipeline produit deux RPM dans les artifacts (`expire_in: never`) :

- `libcdsm-1.0.0-1.fc<dist>.x86_64.rpm` (projet `cdsm/libcdsm`) ;
- `cbash-0.1.0-1.fc<dist>.x86_64.rpm` (projet `cdsm/cbash`).

Sur un tag, ils sont aussi publiés dans le registre **Generic Packages** du
projet (rubrique *Deploy > Package Registry* de GitLab). Télécharger les deux
paquets puis :

```sh
sudo dnf install ./libcdsm-1.0.0-1.fc44.x86_64.rpm \
                 ./cbash-0.1.0-1.fc44.x86_64.rpm
# ou : sudo rpm -Uvh ... puis sudo ldconfig
```

> Les paquets de test ne sont pas signés GPG ; `dnf --nogpgcheck` peut être
> nécessaire.

### Configuration de l'agent (systemd)

Le RPM installe `cdsm-agent`, `sharedvars.so`, le helper `cbash.bash`, la
complétion et les unités `cbash-agent@.socket/.service`.

```sh
# groupe autorisé + compte de service (une fois)
sudo groupadd --system cdsm 2>/dev/null || true
sudo useradd --system --gid cdsm --home-dir /var/lib/cbash --shell /usr/sbin/nologin \
     cdsm-agent 2>/dev/null || true

# configuration protégée du cluster
sudo install -d -m 0750 -o root -g cdsm /etc/cbash
sudo install -m 0640 -o root -g cdsm \
     /usr/share/cbash/cbash.env.example /etc/cbash/moncluster.env
sudoedit /etc/cbash/moncluster.env
# CBASH_TOKEN=...  CBASH_CIDR=192.168.1.0/24  CBASH_PORT=9000  CBASH_BUDGET=1048576

# socket activation : le premier client réveille l'agent
sudo systemctl daemon-reload
sudo systemctl enable --now cbash-agent@moncluster.socket

# utilisateurs autorisés
sudo usermod -aG cdsm alice
sudo usermod -aG cdsm bob
```

Le socket est `/run/cbash/moncluster.sock` (`0660 root:cdsm`). Tous les membres
du groupe `cdsm` partagent les variables de ce cluster.

### Chargement dans bash

```bash
# ~/.bashrc
export CBASH_SOCKET=/run/cbash/moncluster.sock
source /usr/share/cbash/cbash.bash
```

Le helper charge les builtins `shared_export`, `shared_sync`, `shared_get`,
`shared_unset`, `shared_status`, `shared_list` et ajoute `shared_sync` à
`PROMPT_COMMAND` (s'il n'y est pas déjà).

### Rôle des commandes

| Commande | Rôle |
|---|---|
| `shared_export NAME=VALUE ...` | Écrit dans l'agent (SET), crée/met à jour la variable shell locale (attribut exporté + cluster). |
| `shared_sync` | Relit toute la table de l'agent et applique les variables non supprimées dans le shell courant (met aussi à jour leurs attributs exporté/cluster). |
| `shared_get NAME` | **Affiche sur stdout la valeur courante de l'agent** pour `NAME`, sans modifier le shell local. Renvoie une erreur si la variable est absente ou supprimée (tombe). |
| `shared_list` | Affiche `NAME=VALUE` pour toutes les entrées non supprimées de l'agent. |
| `shared_unset NAME` | Écrit une tombe LWW dans l'agent (DEL) et retire la variable locale. |
| `shared_status` | Affiche `max_seen`, le nombre d'entrées et le budget de l'agent. |

Différence importante : `echo "$FOO"` lit la **copie locale** du shell (qui peut
être en retard), `shared_get FOO` interroge l'**agent** (source de vérité du
cluster sur cette machine), et `shared_sync` recopie l'état de l'agent dans
toutes les variables locales. Exemple d'usage script :

```bash
if value=$(shared_get FOO); then
    echo "FOO=$value"
fi
```

## 2. Installation depuis les sources

### libcdsm

```sh
git clone https://gitlab.cloud4t0r.freeddns.org/cdsm/libcdsm.git
cd libcdsm
./autoregenere.sh
cd build
sudo make install
sudo ldconfig
```

Voir `libcdsm/INSTALL.md` pour les prérequis et le RPM.

### cbash

```sh
git clone https://gitlab.cloud4t0r.freeddns.org/cdsm/cbash.git
cd cbash
make CDSM_DIR=../libcdsm             # libcdsm construit dans ../libcdsm/build
make check-all

sudo make install CDSM_DIR=../libcdsm PREFIX=/usr LIBDIR=/usr/lib64
sudo make install-systemd SYSTEMD_UNIT_DIR=/usr/lib/systemd/system
```

En dev sans systemd :

```sh
./build/cdsm-agent --socket /tmp/cbash.sock &
export CBASH_SOCKET=/tmp/cbash.sock
```

### Shell bash patché M4 (`cbash --version`)

Le shell patché (`declare -C`, hook de prompt) se construit à part depuis
Savannah :

```sh
make                                  # libcbashvars.a
sh bash/build_patched.sh              # -> /tmp/cbash-m4/paths.env
. /tmp/cbash-m4/paths.env
"$M4_CBASH" --version
# GNU bash, version 5.3.15(1)-release (...)
# cbash 0.1.0@cloud4t0r
```

## 3. Exemples d'utilisation (bash standard + builtin)

Agent local de test :

```sh
./build/cdsm-agent --socket /tmp/cbash.sock &
export CBASH_SOCKET=/tmp/cbash.sock
```

Shell A :

```bash
source /usr/share/cbash/cbash.bash   # ou enable -f ... pour chaque builtin

shared_export FOO=bar
echo "$FOO"                          # bar
env | grep '^FOO='                   # FOO=bar (attribut exporté)
shared_get FOO                       # bar
shared_list                          # FOO=bar
shared_status                        # max_seen=... count=... budget=...
```

Shell B (même agent) :

```bash
shared_sync
echo "$FOO"                          # bar
```

Mise à jour / suppression :

```bash
shared_export FOO=baz                # met à jour l'agent et le shell
shared_unset FOO                     # tombe LWW + unset local
shared_get FOO                       # erreur : variable supprimée
```

### Multi-machines

Sur chaque machine, lancer un agent avec le **même token, CIDR et port** (via
`/etc/cbash/<cluster>.env` et `systemctl enable --now cbash-agent@<cluster>.socket`).
Les agents synchronisent leurs tables par LWW ; `shared_sync` (ou le prompt)
applique les valeurs distantes dans chaque shell.

## 4. Exemples avec le shell patché M4

```bash
. /tmp/cbash-m4/paths.env
export CBASH_SOCKET=/tmp/cbash.sock
"$M4_CBASH" --version
"$M4_CBASH" --noprofile --norc
```

Dans ce shell, charger le builtin :

```bash
enable -f /tmp/cbash-m4/sharedvars-bash53.so shared_export
declare -C FOO=bar          # variable partagée (attribut C)
FOO=baz                     # SET automatique vers l'agent
shared_get FOO              # baz
declare -Cx EXPORTED=1      # partagée + exportée vers l'environnement
env | grep '^EXPORTED='     # EXPORTED=1
declare +C FOO              # retire l'attribut cluster
unset FOO                   # UNSET propagé
```

Le hook de prompt synchronise les valeurs distantes avant chaque invite, sans
`PROMPT_COMMAND`. `declare -C -a ARR=(...)` est refusé (scalaires uniquement).

## 5. Dépannage

- `CBASH_SOCKET non defini` : exporter `CBASH_SOCKET` ou configurer le helper.
- Connexion refusée : vérifier que l'utilisateur est membre du groupe `cdsm`
  et que `systemctl status cbash-agent@<cluster>.socket` est actif.
- `shared_sync` ne voit pas une valeur : vérifier que les agents ont le même
  token/CIDR/port et que le budget est identique sur tous les nœuds.
- Paquets RPM : `dnf --nogpgcheck install ./libcdsm-*.rpm ./cbash-*.rpm`.
