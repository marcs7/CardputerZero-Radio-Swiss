# RadioSwiss — Changelog

Le modifiche sono raggruppate per release. **[Unreleased]** raccoglie il lavoro in `develop`: non implica che sia già disponibile nello store o in un pacchetto stabile. Prima della pubblicazione, aggiornare la versione in `CMakeLists.txt` e `app-builder.json` e spostare le note nella sezione della release.

## [Unreleased] — prossima release prevista: 0.2.0

### Nuove feature

- **Uscita MQTT opzionale**: RadioSwiss può inoltrare a un broker MQTT i pacchetti APRS ricevuti via radio su VHF o LoRa. Ogni messaggio contiene il TNC2 e metadati JSON (`origin`, `src`, `gated`; LoRa aggiunge `rssi_dbm` e `snr_db`). I pacchetti ricevuti da APRS-IS e i pacchetti locali non vengono inoltrati. QoS 0, publish-only: il broker non può inviare comandi all'app.
- **Avvisi ADS-B di emergenza**: mostra una notifica per aeromobile quando viene rilevato un codice squawk 7500 (interferenza illecita), 7600 (avaria radio) o 7700 (emergenza generale), oppure uno stato di emergenza Mode S TC28. La stessa emergenza non genera notifiche ripetute durante la sessione.

### Robustezza e prestazioni

- **Watchdog del ricevitore VHF**: se `rtl_fm` o `direwolf` si interrompe, RadioSwiss prova a riavviarli con attese crescenti e limitate. Dopo il numero massimo di tentativi mostra lo stato di errore invece di riprovare senza fine.
- **Persistenza della sessione**: il log dei pacchetti e l'elenco delle stazioni ascoltate vengono salvati in JSONL in `session.jsonl` nella directory di lavoro dell'app e ripristinati al successivo avvio. Le righe corrotte vengono ignorate; il file aggiornato viene scritto in modo atomico.
- **Riduzione dell'uso CPU a riposo**: il loop UI attende il prossimo timer LVGL invece di usare un'attesa attiva; il menu evita ridisegni non necessari.

### Configurazione MQTT

L'uscita MQTT è **disattivata per default** e non cambia le regole APRS-IS, il gating o le funzioni TX. Per abilitarla, configurare `/etc/radio-swiss.conf` (oppure la copia utente `~/.config/radio-swiss/radio-swiss.conf`):

```ini
[mqtt]
enabled=yes
host=broker.example.net
port=1883
tls=no
topic=radioswiss/packets
username=
password=
```

La pagina Settings permette di attivare/disattivare l'uscita e cambiare broker (`host` o `host:porta`) e topic. TLS e credenziali si impostano nel file di configurazione; la password è memorizzata in chiaro, quindi proteggere l'accesso al file. Per TLS usare `tls=yes` e la porta TLS del broker, tipicamente `8883`.

Il client usa MQTT 3.1.1, QoS 0, senza retain; mantiene la connessione e ritenta con backoff se il broker non è disponibile. La pubblicazione è best effort: QoS 0 non garantisce la consegna. APRS.fi non è supportato come destinazione di upload: il servizio offre API di consultazione, non un endpoint pubblico per inviare pacchetti.

## [0.1.1]

- Mappa polare dell'aeromobile selezionato in ADS-B: traccia, vettore di direzione, altri aeromobili, aeroporti di rotta e posizione locale. Navigazione e zoom da tastiera; dettagli e ritorno alla lista.
- Migliorata la visualizzazione dell'orologio nella barra di stato.

## [0.1.0]

- Prima release pubblica di RadioSwiss per CardputerZero. Vedi README e note della release GitHub per funzioni e istruzioni d'uso.
