# Guida al CIA piccolo

Come mettere *New Super Mario Bros. Wii* su un 3DS partendo dalla **tua** copia del gioco.
Il CIA piccolo (circa 12 MB) contiene solo il programma; i dati del gioco stanno sulla
scheda SD. Quando esce un aggiornamento reinstalli solo il CIA.

> [!IMPORTANT]
> **Il CIA non si scarica e non si passa ad altri: ognuno crea il proprio.** Dentro c'è il
> codice del gioco tradotto, che è di Nintendo. Lo stesso vale per `game.iso` e
> `rel_image.bin`. Da condividere c'è questo progetto, non i file che produce.

> [!NOTE]
> Il port è sperimentale. Su un Old 3DS o 2DS è ancora molto lento.

## Cosa ti serve

- Un 3DS o 2DS, di qualsiasi modello, con **Luma3DS** e **FBI**.
- Una scheda SD con circa 5 GB liberi.
- La tua immagine disco di *New Super Mario Bros. Wii*, **versione USA rev 2 (SMNE01)**, non
  crittografata. Le altre versioni non funzionano.
- Un PC Windows con [Python](https://www.python.org/) 3.10 o più recente (durante
  l'installazione spunta **"Add python.exe to PATH"**) e
  [devkitPro](https://devkitpro.org/wiki/Getting_Started) con il gruppo **3ds-dev**.

## 1. Crea il CIA

1. Scarica questo progetto e apri la sua cartella.
2. Copiaci dentro l'immagine disco e chiamala `nsmbwii.iso`.
3. Apri il terminale nella cartella e scrivi:

```powershell
.\build quick
```

La prima volta ci vuole parecchio. Alla fine trovi `nsmbw3ds.cia` nella cartella del progetto
e `rel_image.bin` in `build/gen/`.

> Se dice che l'immagine è crittografata, convertila con Dolphin: tasto destro sul gioco →
> *Converti file…* → ISO.

## 2. Prepara la scheda SD

Crea la cartella `3ds/nsmbw` e mettici questi due file:

```
SD:/3ds/nsmbw/
├── game.iso          la tua nsmbwii.iso, rinominata
└── rel_image.bin     da build/gen/
```

Copia anche `nsmbw3ds.cia` dove vuoi sulla SD, per esempio in `SD:/cias/`.

Se la SD è in FAT32, `game.iso` deve essere più piccola di 4 GB.

## 3. Installa e gioca

1. Sul 3DS apri **FBI** → *SD* → la cartella del CIA → `nsmbw3ds.cia` → *Install CIA*.
2. Torna al menu HOME e apri il gioco.

I salvataggi finiscono in `SD:/3ds/nsmbw/save/`.

| Tasto | Cosa fa |
|---|---|
| Croce direzionale / Pad scorrevole | muoversi |
| A / B | saltare |
| Y | correre, lanciare |
| X / L / R | girare su sé stessi, afferrare |
| START | pausa |
| SELECT | tasto − |
| START + SELECT | uscire |

## Audio

Sul **New 3DS** è acceso se sulla SD c'è `SD:/3ds/dspfirm.cdc`: si crea aprendo una volta
**DSP1** sulla console. Su **Old 3DS e 2DS** è spento: per accenderlo serve anche un
file vuoto `enable_audio` in `SD:/3ds/nsmbw/`. I suoni li riproduce il chip audio della console.

## Aggiornare

1. Scarica la versione nuova del progetto e rilancia `.\build quick`.
2. Installa il nuovo `nsmbw3ds.cia` con FBI, sopra quello vecchio.
3. Ricopia **sempre** anche `rel_image.bin` da `build/gen/`: funziona solo insieme al `.cia`
   compilato con lui.

`game.iso` e i salvataggi non si toccano.

## Opzioni

Per attivarne una, crea un file vuoto con quel nome, senza estensione, in `SD:/3ds/nsmbw/`:

| File | Effetto |
|---|---|
| `map_anim` | riaccende le animazioni di cespugli, acqua e fiori (più lento) |
| `aspect_4_3` | immagine in 4:3 |
| `no_skip_intro` | non salta il filmato iniziale |
| `no_audio` | spegne l'audio |
| `enable_audio` | accende l'audio anche su Old 3DS (serve `dspfirm.cdc`) |

## Qualcosa non va?

| Problema | Soluzione |
|---|---|
| Il gioco non parte | controlla i nomi: `game.iso` e `rel_image.bin`, dentro `SD:/3ds/nsmbw/`. Windows può nascondere le estensioni, e il file diventa `game.iso.iso` |
| Il log dice `bad header` o `is of another version` | ricopia `rel_image.bin` da `build/gen/` |
| Non si sente nulla su New 3DS | manca `dspfirm.cdc` (vedi *Audio*) |
| "Not enough memory" | hai aperto il `.3dsx`: usa il CIA |
| Si blocca o si chiude | apri una segnalazione con `log.txt` e, se ci sono, `crash.txt` o `hang.txt`, da `SD:/3ds/nsmbw/` |

Altri dettagli, in inglese: [BUILDING.md](BUILDING.md).
