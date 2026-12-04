// 04/12/2026 16:30 - Catalogue complet (cars/all.txt) telecharge UNE fois au demarrage, avant la telemetrie, puis garde en memoire vive : apres un premier telechargement HTTPS en course, le plus grand bloc libre tombait de ~95 Ko a ~45 Ko (memoire fragmentee) et plus aucune fiche ne pouvait etre demandee ; plus de tache FreeRTOS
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

// Fiches produites chaque semaine par le robot GitHub (scripts/update_cars_data.py)
// dans la branche "cars-data" du fork. Le HUD lit le catalogue complet cars/all.txt :
//   ver=1.72
//   count=122
//   3352|3|FR|6800|6000|52|474|1243|474|1243|470|1250|GR Supra Racing Concept '18
//   (code|groupe|transmission|regime puissance max|regime couple max|% poids AV|
//    BoP H PS|kg|BoP M PS|kg|BoP B PS|kg|nom)
// Transmission et regimes viennent du site officiel (valeurs d'origine) ; puissance
// et poids sous BoP (3 types de circuits) et repartition des masses de GT Engine.
//
// Le catalogue (environ 10 Ko) est telecharge UNE seule fois, au demarrage, avant
// la telemetrie : la connexion HTTPS a besoin d'environ 40 Ko d'un seul tenant, qui
// ne se retrouvent plus une fois la memoire morcelee par la reception des paquets
// GT7. Il est ensuite garde en memoire vive (environ 7 Ko) et consulte a chaque
// retour en piste, sans reseau. Pas de fiche (Gr.N, voiture inconnue) : rien ne se passe.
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

	// Resultat du chargement du catalogue au demarrage.
	enum LoadResult : uint8_t
	{
		LOAD_NOT_DONE,	// pas encore tente
		LOAD_OK,	// catalogue en memoire
		LOAD_NO_WIFI,	// Wi-Fi deconnecte
		LOAD_LOW_MEMORY,	// pas assez de memoire d'un seul tenant pour HTTPS
		LOAD_FAILED,	// erreur reseau (code dans lastHttpCode())
		LOAD_UNREADABLE,	// fichier recu mais illisible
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
	// Catalogue : telecharge au demarrage, puis consulte en memoire vive
	// ---------------------------------------------------------------------
	LoadResult loadCatalog()
	{
		loadResult_ = downloadCatalog();
		Serial.printf("[CarData] catalogue : resultat %d, %u fiches, BoP %s, plus grand bloc libre %u o\n",
			loadResult_, static_cast<unsigned>(count_), version_, ESP.getMaxAllocHeap());
		return loadResult_;
	}

	LoadResult loadResult() const { return loadResult_; }
	size_t catalogCount() const { return count_; }
	const char *catalogVersion() const { return version_; }

	// Fiche de la voiture dans le catalogue (false : pas de fiche, Gr.N par exemple).
	bool find(int32_t carCode, Sheet &sheet) const
	{
		for (size_t i = 0; i < count_; ++i)
		{
			const Entry &e = entries_[i];
			if (e.carCode != carCode) continue;
			sheet = Sheet();
			sheet.carCode = carCode;
			sheet.group = e.group;
			snprintf(sheet.version, sizeof(sheet.version), "%s", version_);
			snprintf(sheet.name, sizeof(sheet.name), "%s", e.name);
			memcpy(sheet.values.v, e.values, sizeof(e.values));
			return true;
		}
		return false;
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

	// Une fiche du catalogue en memoire vive (environ 56 octets).
	struct Entry
	{
		int32_t carCode;
		uint8_t group;
		uint16_t values[FIELD_COUNT];
		char name[32];	// comme Sheet::name
	};

	LoadResult downloadCatalog()
	{
		if (WiFi.status() != WL_CONNECTED) return LOAD_NO_WIFI;
		Serial.printf("[CarData] catalogue : memoire libre %u o, plus grand bloc %u o\n",
			ESP.getFreeHeap(), ESP.getMaxAllocHeap());
		if (ESP.getMaxAllocHeap() < CARDATA_MIN_FREE_BLOCK) return LOAD_LOW_MEMORY;
		String body;
		{
			// Fichier public de quelques chiffres, verifies a la lecture et soumis a
			// OUI / NON en cas d'ecart : pas de verification du certificat (evite de
			// figer dans le firmware un certificat racine qui change).
			WiFiClientSecure client;
			client.setInsecure();
			// Sans cela, la negociation TLS peut attendre jusqu'a 120 s (valeur par defaut).
			client.setHandshakeTimeout((CARDATA_TIMEOUT_MS + 999) / 1000);
			HTTPClient http;
			http.setConnectTimeout(CARDATA_TIMEOUT_MS);
			http.setTimeout(CARDATA_TIMEOUT_MS);
			lastHttpCode_ = -1;
			if (http.begin(client, CARDATA_CATALOG_URL))
			{
				lastHttpCode_ = http.GET();
				if (lastHttpCode_ == 200) body = http.getString();
				http.end();
			}
		}	// connexion HTTPS liberee ici, avant d'allouer le catalogue
		if (lastHttpCode_ != 200) return LOAD_FAILED;
		return parseCatalog(body.c_str()) ? LOAD_OK : LOAD_UNREADABLE;
	}

	// Lignes "ver=", "count=" puis une ligne par voiture (voir l'en-tete du fichier).
	bool parseCatalog(const char *text)
	{
		size_t expected = 0;
		const char *line = text;
		while (*line)
		{
			const char *end = strchr(line, '\n');
			const size_t length = end ? static_cast<size_t>(end - line) : strlen(line);
			char buffer[128];
			const size_t copy = min(length, sizeof(buffer) - 1);
			memcpy(buffer, line, copy);
			buffer[copy] = '\0';
			if (copy > 0 && buffer[copy - 1] == '\r') buffer[copy - 1] = '\0';

			if (!strncmp(buffer, "ver=", 4))
				snprintf(version_, sizeof(version_), "%s", buffer + 4);
			else if (!strncmp(buffer, "count=", 6))
			{
				expected = static_cast<size_t>(atol(buffer + 6));
				if (expected == 0 || expected > CARDATA_MAX_CARS || entries_) return false;
				entries_ = static_cast<Entry *>(calloc(expected, sizeof(Entry)));
				if (!entries_) return false;
				capacity_ = expected;
			}
			else if (entries_ && count_ < capacity_ && buffer[0] >= '0' && buffer[0] <= '9')
			{
				if (parseCarLine(buffer, entries_[count_])) ++count_;
			}
			if (!end) break;
			line = end + 1;
		}
		return count_ > 0;
	}

	// "3352|3|FR|6800|6000|52|474|1243|474|1243|470|1250|nom" (nom en dernier).
	static bool parseCarLine(char *buffer, Entry &e)
	{
		char *fields[13];
		int n = 0;
		char *cursor = buffer;
		fields[n++] = cursor;
		while (n < 13 && (cursor = strchr(cursor, '|')) != nullptr)
		{
			*cursor++ = '\0';
			fields[n++] = cursor;
		}
		if (n != 13) return false;
		e.carCode = atol(fields[0]);
		e.group = static_cast<uint8_t>(bounded(atol(fields[1]), 1, 4));
		e.values[F_DRIVE] = driveCode(fields[2]);
		e.values[F_RPM_POWER] = bounded(atol(fields[3]), 500, ENGINE_RPM_MAX);
		e.values[F_RPM_TORQUE] = bounded(atol(fields[4]), 500, ENGINE_RPM_MAX);
		e.values[F_BALANCE] = bounded(atol(fields[5]), 10, 90);
		for (int i = 0; i < 3; ++i)
		{
			e.values[F_PS_H + 2 * i] = bounded(atol(fields[6 + 2 * i]), 50, 3000);
			e.values[F_KG_H + 2 * i] = bounded(atol(fields[7 + 2 * i]), 300, 3000);
		}
		snprintf(e.name, sizeof(e.name), "%s", fields[12]);
		return e.carCode > 0;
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
	LoadResult loadResult_ = LOAD_NOT_DONE;
	int lastHttpCode_ = 0;
	Entry *entries_ = nullptr;	// catalogue (alloue une fois, jamais libere)
	size_t capacity_ = 0;
	size_t count_ = 0;
	char version_[8] = "";
};
