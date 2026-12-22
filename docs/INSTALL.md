# Installation et utilisation de cbash

cbash est un shell basé sur GNU bash 5.3.15 patché : les variables déclarées
comme variables de cluster (`declare -C`) sont partagées automatiquement avec
l'agent `cdsm-agent`, localement et entre machines. Il n'y a **pas** d'usage du
cluster depuis un bash standard, et **aucune** commande `shared_sync` ou
`shared_get` n'est proposée : la synchronisation et la lecture sont
automatiques.

## 1. Paquets RPM (x86_64)

Le pipeline GitLab produit deux RPM dans les artifacts (`expire_in: never`) du
job `rpm-job` :

- `libcdsm-1.0.1-1.x86_64.rpm` (projet `cdsm/libcdsm`) ;
- `cbash-1.0.1-1.x86_64.rpm` (projet `cdsm/cbash`), qui contient le
  shell `cbash`, l'agent `cdsm-agent`, le builtin `sharedvars.so`, la
  complétion et les unités systemd.

Sur un tag, les paquets sont aussi publiés dans le registre **Generic
Packages** du projet (*Deploy > Package Registry*). Télécharger les deux
paquets puis :

```sh
sudo dnf install ./libcdsm-1.0.1-1.x86_64.rpm \
                 ./cbash-1.0.1-1.x86_64.rpm
# ou : sudo rpm -Uvh ... puis sudo ldconfig
```

> Les paquets CI sont **signés GPG** (voir ci-dessous).
>
> Les paquets CI sont **portables** : construits dans une base **Debian 11
> (glibc 2.31)** avec **OpenSSL, zlib et libtinfo/termcap liés statiquement**.
> Ils ne dépendent pas de `libssl.so.X`/`libcrypto.so.X`, `libz.so.1` ni
> `libtinfo.so.6` ; il faut une glibc ≥ **2.31** (Debian 11+, Ubuntu 22.04+,
> RHEL/Rocky 9+, Fedora récent). Pour une glibc antérieure (RHEL/Rocky 8,
> Debian 10…) ou une libc non-glibc, **installer depuis les sources** dans
> l'environnement cible (section 4).

### Vérification de la signature RPM

Les RPM `libcdsm` et `cbash` sont signés par la clé `Cloud4t0r RPM Signing
<superbezo@gmail.com>` :

- empreinte : `96212C2ED364CDF09CDD09CAFF491709126ABD7C` ;
- validité : jusqu'au 2029-12-31 ;
- clé publique dans les dépôts : `packaging/RPM-GPG-KEY-cloud4t0r.asc`.

Avant d'installer :

```sh
curl -fsSL https://gitlab.cloud4t0r.freeddns.org/cdsm/libcdsm/-/raw/main/packaging/RPM-GPG-KEY-cloud4t0r.asc \
    | sudo rpm --import -
rpm --checksig ./libcdsm-1.0.1-1.x86_64.rpm ./cbash-1.0.1-1.x86_64.rpm
```

La clé est aussi installée par `libcdsm` dans
`/usr/share/keyrings/RPM-GPG-KEY-cloud4t0r.asc`. Sans clé importée, `dnf`
peut demander de confirmer ou nécessiter `--nogpgcheck` (non recommandé).

### Configuration de l'agent (systemd)

```sh
# groupe autorisé + compte de service (une fois)
sudo groupadd --system cdsm 2>/dev/null || true
sudo useradd --system --gid cdsm --home-dir /var/lib/cbash-agent \
     --shell /usr/sbin/nologin cdsm-agent 2>/dev/null || true

# configuration protégée du cluster (token inaccessible aux utilisateurs)
sudo install -d -m 0750 -o root -g cdsm /etc/cbash
sudo install -m 0600 -o root -g root \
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
du groupe `cdsm` partagent les variables de ce cluster. Le fichier
`/etc/cbash/moncluster.env` reste en `0600 root:root` : systemd lit
`EnvironmentFile=` en tant que manager root avant de lancer l'agent sous
`cdsm-agent`, donc le token réseau n'est pas lisible par les utilisateurs du
groupe `cdsm`. Le répertoire `/etc/cbash` est en `0750 root:cdsm` pour que les
membres du groupe `cdsm` puissent lister les noms de clusters (sans lire les
fichiers `.env`). Pour une installation existante :
`sudo chown root:cdsm /etc/cbash && sudo chmod 0750 /etc/cbash && sudo chown root:root /etc/cbash/*.env && sudo chmod 0600 /etc/cbash/*.env`.

### Lancer cbash

Indiquer le socket de l'agent (par exemple dans `~/.bashrc`) :

```bash
export CBASH_SOCKET=/run/cbash/moncluster.sock
exec cbash
```

Si `CBASH_SOCKET` n'est pas définie au démarrage et qu'il n'existe **qu'un
seul** fichier `/etc/cbash/<cluster>.env`, `cbash` sélectionne et exporte
automatiquement `CBASH_SOCKET=/run/cbash/<cluster>.sock`. S'il existe plusieurs
clusters (ou aucun), la variable reste non définie ; `declare -C` affiche alors
une erreur listant les clusters présents dans `/etc/cbash` et la valeur à
définir (ex. `export CBASH_SOCKET=/run/cbash/moncluster.sock`).

Le répertoire `/etc/cbash` doit être en `0750 root:cdsm` (les fichiers `.env`
restent en `0600 root:root`) pour que les membres du groupe `cdsm` puissent
lister les clusters disponibles.

Au démarrage, `cbash` charge automatiquement
`/usr/lib64/cbash/sharedvars.so` (ou `/usr/lib/cbash/sharedvars.so`) et active
les hooks de synchronisation. Aucun `source`, `enable -f` ni `PROMPT_COMMAND`
n'est à configurer.

## 2. Commandes et sémantique

| Opération | Commande | Effet |
|---|---|---|
| Déclarer/partager | `declare -C FOO=bar` | Crée la variable locale marquée `C` et l'écrit dans l'agent. |
| Mettre à jour | `FOO=baz` | L'affectation est propagée immédiatement à l'agent. |
| Supprimer | `unset FOO` | Écrit une tombe LWW dans l'agent et retire la variable locale. |
| Partager + exporter | `declare -Cx FOO=bar` | Variable cluster et exportée dans l'environnement des processus enfants. |
| Quitter le cluster | `declare +C FOO` | Retire l'attribut cluster : les affectations suivantes restent locales. |
| Voir la table | `shared_list` | Affiche `NAME=VALUE` des variables non supprimées de l'agent. |
| État de l'agent | `shared_status` | Affiche `max_seen`, le nombre d'entrées et le budget. |
| Raccourci export+cluster | `shared_export FOO=bar` | Écrit dans l'agent et marque la variable locale `C` et `x`. |
| Suppression explicite | `shared_unset FOO` | Écrit une tombe et retire la variable locale (équivalent administrable de `unset`). |
| Reset du cluster | `shared_reset --yes` | Efface toutes les variables via un marqueur de reset LWW ; les shells ouverts nettoient leurs variables `C` au sync suivant. |

### Synchronisation automatique

- **Shell interactif** : le builtin garde un abonnement persistant
  `SUBSCRIBE` auprès de l'agent ; chaque changement local ou fusionné envoie
  une notification de révision (`NOTIFY`). Le hook interne (sans
  `PROMPT_COMMAND`) ne relit la table (`LIST`) que si une notification est
  arrivée (ou à la première synchro / après reconnexion). Les variables
  distantes apparaissent et les tombes distantes retirent les variables
  locales entre deux commandes.
- **Scripts et `cbash -c`** : la table est relue avant la première commande et
  avant chaque commande de haut niveau d'un script. Une variable récupérée
  ainsi porte l'attribut `C` ; ses affectations ultérieures sont propagées.
- **Pendant une commande longue** : la notification est mise en file et la
  synchronisation s'applique avant la commande suivante, pas en arrière-plan au
  milieu d'une commande bloquante (bash reste mono-thread pour ses variables).
- **Conflits** : chaque écriture reçoit un couple Lamport `(version, origine)` ;
  en cas d'écritures concurrentes sur la même clé, le gagnant LWW est
  déterministe et identique sur tous les nœuds.

`declare -C` n'est valable que pour des variables scalaires : les tableaux,
tableaux associatifs, namerefs et attributs de casse/integer sont refusés.
`declare -C` seul n'exporte pas dans l'environnement ; combiner avec `-x`
(`declare -Cx`) pour exporter.

## 3. Exemples

Agent local de test :

```sh
./build/cdsm-agent --socket /tmp/cbash.sock &
export CBASH_SOCKET=/tmp/cbash.sock
cbash
```

Dans cbash :

```bash
declare -C FOO=bar
echo "$FOO"                 # bar
shared_list                 # FOO=bar
shared_status               # max_seen=... count=... budget=...
```

Un second cbash sur le même agent (ou une autre machine du cluster) :

```bash
cbash
echo "$FOO"                 # bar : synchronisé automatiquement
FOO=baz
unset BAR
```

Dans le premier cbash, la valeur est mise à jour automatiquement avant la
commande suivante ; un `unset` distant retire la variable locale.

### Multi-machines

Sur chaque machine, lancer un agent avec le **même token, CIDR et port** (via
`/etc/cbash/<cluster>.env` et `systemctl enable --now cbash-agent@<cluster>.socket`).
Les agents synchronisent leurs tables par LWW ; `cbash` applique les valeurs
distantes automatiquement.

## 4. Installation depuis les sources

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

### cbash (shell patché + agent)

Prérequis : `gcc make patch curl git` et les en-têtes bash
(`bash-devel` sur Fedora, `bash-builtins` sur Debian/Ubuntu), plus les
dépendances de libcdsm (OpenSSL ≥ 3.2 avec Argon2id, zlib, autoconf ≥ 2.69,
automake, libtool). Si la distribution fournit OpenSSL < 3.2 (Debian 10/11/12,
Ubuntu 22.04…), suivre la recette OpenSSL 3.5.4 de `libcdsm/INSTALL.md` et
exporter `CPPFLAGS`/`LDFLAGS`/`LIBS` avant les deux compilations.

```sh
git clone https://gitlab.cloud4t0r.freeddns.org/cdsm/cbash.git
cd cbash
make CDSM_DIR=../libcdsm             # agent + libcbashvars + builtin

# Shell cbash = bash 5.3.15 + patchs GNU 001..015 + patch cbash-cluster
sh bash/build_patched.sh             # -> /tmp/cbash-m4/paths.env
. /tmp/cbash-m4/paths.env
make CDSM_DIR=../libcdsm check-m4 M4_BASH="$M4_BASH" M4_SHAREDVARS="$M4_SHAREDVARS"
make CDSM_DIR=../libcdsm check-asan-m4 M4_BASH="$M4_BASH" \
     M4_SHAREDVARS_ASAN="$M4_SHAREDVARS_ASAN"

sudo make install CDSM_DIR=../libcdsm PREFIX=/usr LIBDIR=/usr/lib64
sudo make install-cbash M4_CBASH="$M4_CBASH" M4_SHAREDVARS="$M4_SHAREDVARS" \
     PREFIX=/usr LIBDIR=/usr/lib64
sudo make install-systemd SYSTEMD_UNIT_DIR=/usr/lib/systemd/system
sudo ldconfig
```

`build_patched.sh` clone le tag Savannah `bash-5.3` (avec repli tarball GNU et
miroirs GNU de repli si Savannah/ftp.gnu.org sont indisponibles), applique les
patchs officiels GNU `bash53-001..015` puis `bash/cbash-cluster.patch`,
compile bash et le builtin `sharedvars.so` contre les en-têtes patchés.

> Matrice validée le 2026-12-17 : RPM portables sur Fedora 44 (glibc 2.43) et
> Rocky Linux 9.9 (glibc 2.34) ; installation depuis les sources sur Debian 10
> (glibc 2.28), Debian 11 (glibc 2.31) et Ubuntu 22.04 (glibc 2.35), avec
> OpenSSL 3.5.4 statique pour ces trois dernières.

En dev sans installation :

```sh
./build/cdsm-agent --socket /tmp/cbash.sock &
export CBASH_SOCKET=/tmp/cbash.sock
. /tmp/cbash-m4/paths.env
export CBASH_BUILTIN="$M4_SHAREDVARS"   # en dev (sinon chemins installés)
"$M4_CBASH" --noprofile --norc
```

Pour le shell de dev, l'auto-chargement utilise d'abord `$CBASH_BUILTIN`
(chemin du `.so`), puis les chemins installés. Vérification :

```sh
"$M4_CBASH" --version
# GNU bash, version 5.3.15(1)-release (...)
# cbash 1.0.1@cloud4t0r
```

## 5. Tombes, GC automatique et remise à zéro

Chaque `unset`/suppression laisse une entrée `deleted` (tombe LWW) qui consomme
le budget (`shared_status` affiche `count` tombes comprises). Deux mécanismes
de purge existent :

### GC automatique périodique (par défaut)

L'agent purge les tombes dont l'âge dépasse un TTL, périodiquement :

| Variable | Défaut | Rôle |
|---|---|---|
| `CBASH_TOMBSTONE_TTL_S` | `604800` (7 jours) | Âge minimal d'une tombe avant purge (timestamp `deleted_at` enregistré à la suppression). |
| `CBASH_GC_INTERVAL_S` | `60` | Intervalle entre deux passes de GC (`0` désactive le GC périodique). |

Une tombe n'est supprimée que si `deleted_at + TTL <= maintenant` (horloge
Unix de l'agent). **Choisir un TTL supérieur à la durée d'indisponibilité
maximale d'un nœud** : un nœud resté hors ligne plus longtemps que le TTL
pourrait, en revenant avec une ancienne valeur, la réintroduire après la
disparition de la tombe. Pour un cluster critique, augmenter le TTL ou faire une remise à zéro
coordonnée.

### Reset LWW immédiat

Pour purger la table sans arrêter les agents, utiliser le **reset LWW** :

```bash
shared_reset --yes
```

`shared_reset --yes` efface toutes les entrées de l'agent local et pose un
marqueur `(reset_version, reset_origin)` supérieur au `max_seen` courant. Ce
marqueur se propage par le merge LWW normal :

- un autre nœud qui reçoit le marqueur remplace sa table par la table gagnante
  et repart vide (les anciennes entrées/tombes ne peuvent pas ressusciter) ;
- un shell `cbash` ouvert retire automatiquement ses variables locales `C`
  absentes de la nouvelle table au prompt/commande suivant ;
- les écritures faites après le reset reçoivent des versions supérieures au
  marqueur et se synchronisent normalement ;
- en cas de resets concurrents, `(reset_version, reset_origin)` départage de
  façon déterministe.

`shared_reset` sans `--yes` est refusé. La commande efface **toutes** les
variables du cluster : c'est une opération d'administration.

En repli (ou pour repartir d'un état totalement neuf, y compris anciens
segments), on peut aussi arrêter tous les agents puis les redémarrer :

```sh
# sur chaque nœud
sudo systemctl stop cbash-agent@moncluster.service cbash-agent@moncluster.socket
pgrep -a cdsm-agent || true        # doit ne rien renvoyer
sudo systemctl start cbash-agent@moncluster.socket
```

Le GC automatique est couvert par `make check` et `make check-agent` ; le
reset LWW et la remise à zéro par arrêt/redémarrage par `make check-transport`
et `make check-m4`.

## 6. Dépannage

- `CBASH_SOCKET non defini` : avec un seul cluster dans `/etc/cbash`, `cbash`
  le sélectionne automatiquement ; avec 0 ou plusieurs clusters, exporter
  `CBASH_SOCKET` avant de lancer `cbash` (la liste des clusters disponibles est
  affichée par `declare -C`). Vérifier que `/etc/cbash` est lisible par le
  groupe `cdsm` (`0750 root:cdsm`).
- Connexion refusée : vérifier que l'utilisateur est membre du groupe `cdsm`
  et que `systemctl status cbash-agent@<cluster>.socket` est actif.
- Variable non mise à jour : vérifier que l'agent est joignable, que les
  agents ont le même token/CIDR/port et que le budget est identique sur tous
  les nœuds. La synchronisation a lieu avant chaque commande/prompt, pas
  pendant une commande déjà en cours.
- `shared_sync` ou `shared_get` : ces commandes n'existent pas dans cbash ;
  utiliser directement la variable (`$FOO`) ou `shared_list`/`shared_status`.
- Vérification RPM : importer `packaging/RPM-GPG-KEY-cloud4t0r.asc` avec
  `rpm --import`, puis `rpm --checksig ./libcdsm-1.0.1-1.x86_64.rpm`
  (empreinte `96212C2ED364CDF09CDD09CAFF491709126ABD7C`).
