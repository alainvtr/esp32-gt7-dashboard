// 29/11/2026 21:15 - save() signale un echec d'ecriture en flash (memoire de reglages pleine ?)
// 29/11/2026 21:00 - Delai de negociation TLS ramene a CARDATA_TIMEOUT_MS (120 s par defaut : une tache bloquee faisait ignorer en silence les voitures suivantes) ; request() et poll() rendent un etat, affiche a l'ecran en cas d'echec
// 29/11/2026 15:30 - Creation : fiches voitures Gr.1 a Gr.4 telechargees depuis la branche cars-data du fork (robot GitHub), comparees a ce que le HUD utilise et memorisees en flash
#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "tuning.h"

// Fiche d'une voiture, produite chaque semaine par le robot GitHub
// (scripts/update_cars_data.py) dans la branche "cars-data" du fork :
//   id=3352  name=...  ver=1.72  grp=3  dt=FR  rpm_pwr=6800  rpm_trq=6000
//   bal_f=52  h=PS,kg  m=PS,kg  l=PS,kg
// Transmission et regimes viennent du site officiel (valeurs d'origine) ; puissance
// et poids sous BoP (3 types de circuits) et repartition des masses de GT Engine.
//
// Le telechargement (HTTPS, une seconde environ) tourne dans une tache FreeRTOS
// sur le coeur 0 : le tableau de bord (coeur 1) n'est jamais bloque. Une voiture
// n'est demandee qu'une fois par mise sous tension. Pas de fiche (Gr.N, voiture
// inconnue) : rien ne se passe.
//
// Memoire : transmission et regimes restent ou ils etaient (RaceEngineer : cles
// "c" et "m") ; cette classe ne garde en flash (espace "gt7car") que le reste de
// la fiche (cle "s<carCode>") et l'empreinte de valeurs refusees par NON (cle "r").
class CarData
{
public:
	// Valeurs comparees entre la fiche et ce que le HUD utilise. 0 = inconnu.
	enum Field : uint8_t
	{
		F_DRIVE,	// transmission (code DRIVE_*, ci-dessous)
		F_RPM_TORQUE,	// regime de couple max (tr/min)
		F_RPM_POWER,	// regime de puissance max (tr/min)
		F_BALANCE,	// part du poids sur l'avant (%)
		F_PS_H, F_KG_H,	// BoP haute vitesse : puissance (PS), poids (kg)
		F_PS_M, F_KG_M,	// BoP moyenne vitesse
		F_PS_L, F_KG_L,	// BoP basse vitesse
		FIELD_COUNT
	};
	// Les 3 premiers champs sont tenus par l'ingenieur de course (RaceEngineer).
	static constexpr int FIRST_STORED_FIELD = F_BALANCE;
	// DRIVE_FF_4WD : choix "FF/4WD" de l'ingenieur, qui ne distingue pas les deux.
	enum Drive : uint8_t { DRIVE_NONE, DRIVE_FR, DRIVE_MR, DRIVE_RR, DRIVE_FF, DRIVE_4WD, DRIVE_FF_4WD };
	enum Bop : uint8_t { BOP_H, BOP_M, BOP_L, BOP_COUNT };

	struct Values
	{
		uint16_t v[FIELD_COUNT] = {};
	};

	// Fiche complete (telechargee ou memorisee).
	struct Sheet
	{
		int32_t carCode = 0;
		uint8_t group = 0;	// 1 a 4
		char version[8] = "";	// version BoP de GT Engine, ex. "1.72"
		char name[32] = "";
		Values values;
	};

	enum FetchStatus : uint8_t { FETCH_IDLE, FETCH_RUNNING, FETCH_DONE };

	// Suite donnee a une demande (affichee a l'ecran si ce n'est pas un depart normal).
	enum RequestResult : uint8_t
	{
		REQUEST_STARTED,	// telechargement lance
		REQUEST_ALREADY_DONE,	// voiture deja demandee depuis la mise sous tension
		REQUEST_NO_CAR,	// code voiture inconnu (0)
		REQUEST_BUSY,	// telechargement precedent pas encore termine
		REQUEST_NO_WIFI,	// Wi-Fi deconnecte
		REQUEST_LOW_MEMORY,	// pas assez de memoire d'un seul tenant pour HTTPS
		REQUEST_TASK_FAILED,	// tache non creee
	};

	// Resultat d'un telechargement termine.
	enum PollResult : uint8_t
	{
		POLL_NONE,	// rien de nouveau
		POLL_SHEET,	// fiche valide
		POLL_NOT_FOUND,	// pas de fiche pour cette voiture (Gr.N...) : normal
		POLL_UNREADABLE,	// fiche recue mais illisible
		POLL_FAILED,	// erreur reseau (code dans lastHttpCode())
	};

	static const char *fieldLabel(int field)
	{
		static const char *const labels[FIELD_COUNT] = {
			"Transmission", "Couple max", "Puissance max", "Poids sur l'AV",
			"BoP H : puissance", "BoP H : poids", "BoP M : puissance", "BoP M : poids",
			"BoP B : puissance", "BoP B : poids"};
		return field >= 0 && field < FIELD_COUNT ? labels[field] : "";
	}

	static const char *driveName(uint16_t drive)
	{
		static const char *const names[] = {"--", "FR", "MR", "RR", "FF", "4WD", "FF/4WD"};
		return drive <= DRIVE_FF_4WD ? names[drive] : "--";
	}

	// Texte d'une valeur pour l'affichage ("--" si inconnue).
	static String fieldText(int field, uint16_t value)
	{
		if (value == 0) return "--";
		switch (field)
		{
		case F_DRIVE: return driveName(value);
		case F_RPM_TORQUE:
		case F_RPM_POWER: return String(value) + " tr/min";
		case F_BALANCE: return String(value) + " %";
		case F_PS_H: case F_PS_M: case F_PS_L: return String(value) + " PS";
		default: return String(value) + " kg";
		}
	}

	void begin()
	{
		ready_ = prefs_.begin("gt7car", false);
	}

	// ---------------------------------------------------------------------
	// Telechargement
	// ---------------------------------------------------------------------
	// Demande la fiche de la voiture (une seule fois par mise sous tension).
	RequestResult request(int32_t carCode)
	{
		if (carCode <= 0) return REQUEST_NO_CAR;
		if (carCode == lastRequested_) return REQUEST_ALREADY_DONE;
		if (status_ != FETCH_IDLE)
		{
			Serial.printf("[CarData] voiture %ld : telechargement precedent en cours depuis %lu s\n",
				static_cast<long>(carCode), (millis() - jobStart_) / 1000UL);
			return REQUEST_BUSY;
		}
		if (WiFi.status() != WL_CONNECTED)
		{
			Serial.println("[CarData] Wi-Fi deconnecte, fiche non demandee");
			return REQUEST_NO_WIFI;
		}
		// La connexion HTTPS a besoin d'un bloc d'environ 40 Ko d'un seul tenant.
		const uint32_t largest = ESP.getMaxAllocHeap();
		Serial.printf("[CarData] voiture %ld : memoire libre %u o, plus grand bloc %u o\n",
			static_cast<long>(carCode), ESP.getFreeHeap(), largest);
		if (largest < CARDATA_MIN_FREE_BLOCK)
		{
			Serial.println("[CarData] memoire insuffisante, fiche non demandee");
			return REQUEST_LOW_MEMORY;
		}
		lastRequested_ = carCode;
		jobCode_ = carCode;
		jobHttp_ = 0;
		jobBody_[0] = '\0';
		jobStart_ = millis();
		status_ = FETCH_RUNNING;
		if (xTaskCreatePinnedToCore(fetchTask, "cardata", CARDATA_TASK_STACK, this, 1, nullptr, 0) != pdPASS)
		{
			Serial.println("[CarData] tache de telechargement non creee");
			status_ = FETCH_IDLE;
			lastRequested_ = 0;	// nouvel essai au prochain retour en piste
			return REQUEST_TASK_FAILED;
		}
		return REQUEST_STARTED;
	}

	// A appeler a chaque boucle : resultat d'un telechargement termine.
	PollResult poll(Sheet &sheet)
	{
		if (status_ != FETCH_DONE) return POLL_NONE;
		const int httpCode = jobHttp_;
		lastHttpCode_ = httpCode;
		PollResult result;
		if (httpCode == 200)
			result = parse(jobBody_, jobCode_, sheet) ? POLL_SHEET : POLL_UNREADABLE;
		else if (httpCode == 404)
			result = POLL_NOT_FOUND;
		else
		{
			result = POLL_FAILED;
			lastRequested_ = 0;	// erreur reseau : nouvel essai au prochain retour en piste
		}
		Serial.printf("[CarData] voiture %ld : reponse %d en %lu ms%s\n",
			static_cast<long>(jobCode_), httpCode, millis() - jobStart_,
			result == POLL_SHEET ? ", fiche lue" : result == POLL_NOT_FOUND ? ", pas de fiche" :
			result == POLL_UNREADABLE ? ", fiche illisible" : ", echec");
		status_ = FETCH_IDLE;
		return result;
	}

	int lastHttpCode() const { return lastHttpCode_; }

	// ---------------------------------------------------------------------
	// Fiches memorisees
	// ---------------------------------------------------------------------
	bool load(int32_t carCode, Sheet &sheet)
	{
		sheet = Sheet();
		sheet.carCode = carCode;
		if (!ready_) return false;
		char key[16];
		makeKey('s', carCode, key, sizeof(key));
		if (prefs_.getBytesLength(key) != sizeof(StoredSheet)) return false;
		StoredSheet stored;
		prefs_.getBytes(key, &stored, sizeof(stored));
		if (stored.recordVersion != RECORD_VERSION) return false;
		sheet.group = stored.group;
		memcpy(sheet.version, stored.version, sizeof(sheet.version));
		memcpy(sheet.name, stored.name, sizeof(sheet.name));
		sheet.version[sizeof(sheet.version) - 1] = '\0';
		sheet.name[sizeof(sheet.name) - 1] = '\0';
		for (int f = FIRST_STORED_FIELD; f < FIELD_COUNT; ++f)
			sheet.values.v[f] = stored.values[f - FIRST_STORED_FIELD];
		return true;
	}

	// false si l'ecriture en flash a echoue (espace de reglages plein, par exemple).
	bool save(const Sheet &sheet)
	{
		if (!ready_ || sheet.carCode <= 0) return false;
		StoredSheet stored;
		stored.group = sheet.group;
		memcpy(stored.version, sheet.version, sizeof(stored.version));
		memcpy(stored.name, sheet.name, sizeof(stored.name));
		for (int f = FIRST_STORED_FIELD; f < FIELD_COUNT; ++f)
			stored.values[f - FIRST_STORED_FIELD] = sheet.values.v[f];
		char key[16];
		makeKey('s', sheet.carCode, key, sizeof(key));
		const bool saved = prefs_.putBytes(key, &stored, sizeof(stored)) == sizeof(stored);
		if (!saved)
			Serial.printf("[CarData] voiture %ld : fiche NON enregistree en flash\n", static_cast<long>(sheet.carCode));
		return saved;
	}

	// Empreinte des valeurs refusees par NON : on ne redemande pas pour les memes.
	static uint32_t fingerprint(const Values &values)
	{
		uint32_t hash = 2166136261UL;	// FNV-1a
		for (int f = 0; f < FIELD_COUNT; ++f)
		{
			hash = (hash ^ (values.v[f] & 0xFF)) * 16777619UL;
			hash = (hash ^ (values.v[f] >> 8)) * 16777619UL;
		}
		return hash;
	}

	bool refused(int32_t carCode, const Values &values)
	{
		if (!ready_) return false;
		char key[16];
		makeKey('r', carCode, key, sizeof(key));
		return prefs_.isKey(key) && prefs_.getULong(key, 0) == fingerprint(values);
	}

	void setRefused(int32_t carCode, const Values &values)
	{
		if (!ready_) return;
		char key[16];
		makeKey('r', carCode, key, sizeof(key));
		prefs_.putULong(key, fingerprint(values));
	}

	void clearRefused(int32_t carCode)
	{
		if (!ready_) return;
		char key[16];
		makeKey('r', carCode, key, sizeof(key));
		if (prefs_.isKey(key)) prefs_.remove(key);
	}

	// Comparaison champ par champ : un champ inconnu d'un cote n'est pas un ecart.
	static bool differs(const Values &current, const Values &incoming, int field)
	{
		const uint16_t a = current.v[field];
		const uint16_t b = incoming.v[field];
		if (a == 0 || b == 0 || a == b) return false;
		if (field == F_DRIVE && (a == DRIVE_FF_4WD || b == DRIVE_FF_4WD))
			return !isFfOr4wd(a) || !isFfOr4wd(b);	// "FF/4WD" vaut FF comme 4WD
		return true;
	}

	static bool isFfOr4wd(uint16_t drive)
	{
		return drive == DRIVE_FF || drive == DRIVE_4WD || drive == DRIVE_FF_4WD;
	}

	static bool anyDifference(const Values &current, const Values &incoming)
	{
		for (int f = 0; f < FIELD_COUNT; ++f)
			if (differs(current, incoming, f)) return true;
		return false;
	}

	// Un champ inconnu du HUD et connu de la fiche.
	static bool anyNewField(const Values &current, const Values &incoming)
	{
		for (int f = 0; f < FIELD_COUNT; ++f)
			if (current.v[f] == 0 && incoming.v[f] != 0) return true;
		return false;
	}

	// Fusion : OUI -> valeurs de la fiche partout ; NON -> valeurs actuelles gardees,
	// la fiche ne remplit que les champs encore inconnus.
	static Values merge(const Values &current, const Values &incoming, bool preferIncoming)
	{
		Values result;
		for (int f = 0; f < FIELD_COUNT; ++f)
		{
			const bool takeIncoming = incoming.v[f] != 0 && (preferIncoming || current.v[f] == 0);
			result.v[f] = takeIncoming ? incoming.v[f] : current.v[f];
		}
		return result;
	}

private:
	static constexpr uint8_t RECORD_VERSION = 1;

	// Partie memorisee ici (transmission et regimes : chez RaceEngineer).
	struct StoredSheet
	{
		uint8_t recordVersion = RECORD_VERSION;
		uint8_t group = 0;
		char version[8] = "";
		char name[32] = "";
		uint16_t values[FIELD_COUNT - FIRST_STORED_FIELD] = {};
	};

	static void makeKey(char prefix, int32_t carCode, char *key, size_t size)
	{
		snprintf(key, size, "%c%ld", prefix, static_cast<long>(carCode));
	}

	static void fetchTask(void *arg)
	{
		CarData *self = static_cast<CarData *>(arg);
		char url[160];
		snprintf(url, sizeof(url), "%s%ld.txt", CARDATA_BASE_URL, static_cast<long>(self->jobCode_));
		int httpCode = -1;
		{
			// Fiche publique de quelques chiffres, verifies a la lecture et soumis a
			// OUI / NON en cas d'ecart : pas de verification du certificat (evite de
			// figer dans le firmware un certificat racine qui change).
			WiFiClientSecure client;
			client.setInsecure();
			// Sans cela, la negociation TLS peut attendre jusqu'a 120 s (valeur par defaut).
			client.setHandshakeTimeout((CARDATA_TIMEOUT_MS + 999) / 1000);
			HTTPClient http;
			http.setConnectTimeout(CARDATA_TIMEOUT_MS);
			http.setTimeout(CARDATA_TIMEOUT_MS);
			if (http.begin(client, url))
			{
				httpCode = http.GET();
				if (httpCode == 200)
				{
					const String body = http.getString();
					snprintf(self->jobBody_, sizeof(self->jobBody_), "%s", body.c_str());
				}
				http.end();
			}
		}
		self->jobHttp_ = httpCode;
		self->status_ = FETCH_DONE;
		vTaskDelete(nullptr);
	}

	// Lecture "cle=valeur", une par ligne ; valeurs hors bornes ignorees (0 = inconnu).
	static bool parse(const char *body, int32_t carCode, Sheet &sheet)
	{
		sheet = Sheet();
		sheet.carCode = carCode;
		bool idOk = false;
		const char *line = body;
		while (*line)
		{
			const char *end = strchr(line, '\n');
			const size_t length = end ? static_cast<size_t>(end - line) : strlen(line);
			char text[64];
			const size_t copy = min(length, sizeof(text) - 1);
			memcpy(text, line, copy);
			text[copy] = '\0';
			if (copy > 0 && text[copy - 1] == '\r') text[copy - 1] = '\0';
			char *equal = strchr(text, '=');
			if (equal)
			{
				*equal = '\0';
				const char *key = text;
				const char *value = equal + 1;
				if (!strcmp(key, "id")) idOk = atol(value) == carCode;
				else if (!strcmp(key, "name")) snprintf(sheet.name, sizeof(sheet.name), "%s", value);
				else if (!strcmp(key, "ver")) snprintf(sheet.version, sizeof(sheet.version), "%s", value);
				else if (!strcmp(key, "grp")) sheet.group = static_cast<uint8_t>(bounded(atol(value), 1, 4));
				else if (!strcmp(key, "dt")) sheet.values.v[F_DRIVE] = driveCode(value);
				else if (!strcmp(key, "rpm_trq")) sheet.values.v[F_RPM_TORQUE] = bounded(atol(value), 500, ENGINE_RPM_MAX);
				else if (!strcmp(key, "rpm_pwr")) sheet.values.v[F_RPM_POWER] = bounded(atol(value), 500, ENGINE_RPM_MAX);
				else if (!strcmp(key, "bal_f")) sheet.values.v[F_BALANCE] = bounded(atol(value), 10, 90);
				else if (!strcmp(key, "h")) parsePowerWeight(value, sheet.values, F_PS_H);
				else if (!strcmp(key, "m")) parsePowerWeight(value, sheet.values, F_PS_M);
				else if (!strcmp(key, "l")) parsePowerWeight(value, sheet.values, F_PS_L);
			}
			if (!end) break;
			line = end + 1;
		}
		return idOk;
	}

	// "474,1243" -> puissance (PS) puis poids (kg).
	static void parsePowerWeight(const char *value, Values &values, int powerField)
	{
		values.v[powerField] = bounded(atol(value), 50, 3000);
		const char *comma = strchr(value, ',');
		values.v[powerField + 1] = comma ? bounded(atol(comma + 1), 300, 3000) : 0;
	}

	static uint16_t bounded(long value, long low, long high)
	{
		return value >= low && value <= high ? static_cast<uint16_t>(value) : 0;
	}

	static uint16_t driveCode(const char *text)
	{
		if (!strcmp(text, "FR")) return DRIVE_FR;
		if (!strcmp(text, "MR")) return DRIVE_MR;
		if (!strcmp(text, "RR")) return DRIVE_RR;
		if (!strcmp(text, "FF")) return DRIVE_FF;
		if (!strcmp(text, "4WD")) return DRIVE_4WD;
		return DRIVE_NONE;
	}

	Preferences prefs_;
	bool ready_ = false;
	int32_t lastRequested_ = 0;
	int lastHttpCode_ = 0;
	uint32_t jobStart_ = 0;
	// Echange avec la tache de telechargement (status_ publie en dernier).
	volatile FetchStatus status_ = FETCH_IDLE;
	volatile int32_t jobCode_ = 0;
	volatile int jobHttp_ = 0;
	char jobBody_[512] = "";
};
