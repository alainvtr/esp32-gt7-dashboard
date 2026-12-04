// 04/12/2026 16:30 - Catalogue lu au demarrage (ensureCarCatalog, avant la telemetrie) ; au retour en piste, fiche prise dans le catalogue en memoire, sans reseau ; encart orange si le catalogue n'a pas pu etre charge
// 29/11/2026 21:15 - Encart orange si la fiche n'a pas pu etre enregistree en flash
// 29/11/2026 21:00 - Encart aussi en cas d'echec (Wi-Fi, memoire, telechargement precedent bloque, erreur reseau ou fiche illisible), sur fond orange ; "pas de fiche" (Gr.N) reste silencieux
// 29/11/2026 15:30 - Creation : fiches voitures telechargees (CarData.h) - encart "fiche recuperee" de 3 s au centre du cadran, ecran d'ecart OUI / NON a l'arret, pastille BoP H / M / B de l'ingenieur, nom de la voiture dans les bandeaux
// Ce fichier est inclus DANS la classe SHCustomProtocol, apres RaceEngineerScreen.inc
// (mise en page ENG_*) et AnalysisScreens.inc (selectEngineerCar).

// Encart au centre du cadran RPM : a l'interieur des graduations (rayon 88), sur le
// rapport engage et la vitesse, qui ne sont pas redessines tant qu'il est affiche.
static constexpr int CARDATA_BANNER_X = RADAR_CENTER_X - 80;
static constexpr int CARDATA_BANNER_Y = RADAR_CENTER_Y - 30;
static constexpr int CARDATA_BANNER_WIDTH = 160;
static constexpr int CARDATA_BANNER_HEIGHT = 60;
static constexpr int CARDATA_BANNER_NAME_CHARS = 25;	// police 1 : 6 px par caractere

// Ecran d'ecart : une ligne par valeur, ACTUEL / NOUVEAU, puis NON / OUI.
static constexpr int CARDATA_INFO_Y = 44;
static constexpr int CARDATA_HEADER_Y = 66;
static constexpr int CARDATA_ROW_Y = 86;
static constexpr int CARDATA_ROW_STEP = 17;
static constexpr int CARDATA_COL_CURRENT_X = 210;
static constexpr int CARDATA_COL_NEW_X = 350;
static constexpr int CARDATA_BUTTON_NO = 0;
static constexpr int CARDATA_BUTTON_YES = 1;
static constexpr int CARDATA_NO_X = 8;
static constexpr int CARDATA_YES_X = SCREEN_WIDTH / 2 + 4;
static constexpr int CARDATA_BUTTON_WIDTH = SCREEN_WIDTH / 2 - 12;

// Pastille BoP de l'ingenieur (a la place de "Car <code>") et ses 3 lignes de valeurs.
static constexpr int ENG_BOP_BUTTON_X = ENG_CAR_X;
static constexpr int ENG_BOP_BUTTON_SIZE = 30;
static constexpr int ENG_BOP_TEXT_X = ENG_BOP_BUTTON_X + ENG_BOP_BUTTON_SIZE + 6;
static constexpr int ENG_BUTTON_BOP = ENG_DRIVE_BUTTON_COUNT + 3;

// ---------------------------------------------------------------------------
// Correspondance avec la transmission de l'ingenieur (FF et 4WD confondus)
// ---------------------------------------------------------------------------
static uint16_t carDriveFromEngineer(RaceEngineer::Drivetrain drive)
{
	switch (drive)
	{
	case RaceEngineer::DRIVE_FR: return CarData::DRIVE_FR;
	case RaceEngineer::DRIVE_MR: return CarData::DRIVE_MR;
	case RaceEngineer::DRIVE_RR: return CarData::DRIVE_RR;
	case RaceEngineer::DRIVE_OTHER: return CarData::DRIVE_FF_4WD;
	default: return CarData::DRIVE_NONE;
	}
}

static RaceEngineer::Drivetrain engineerDriveFromCar(uint16_t drive)
{
	switch (drive)
	{
	case CarData::DRIVE_FR: return RaceEngineer::DRIVE_FR;
	case CarData::DRIVE_MR: return RaceEngineer::DRIVE_MR;
	case CarData::DRIVE_RR: return RaceEngineer::DRIVE_RR;
	case CarData::DRIVE_NONE: return RaceEngineer::DRIVE_UNKNOWN;
	default: return RaceEngineer::DRIVE_OTHER;
	}
}

// ---------------------------------------------------------------------------
// Fiche de la voiture en piste
// ---------------------------------------------------------------------------
// Fiche memorisee de la voiture en piste (relue quand la voiture change).
const CarData::Sheet &carSheet()
{
	if (carSheetCode_ != currentCarCode)
	{
		carSheetCode_ = currentCarCode;
		carSheetKnown_ = carData.load(currentCarCode, carSheet_);
		bopView_ = CarData::BOP_M;	// valeurs "moyenne vitesse" par defaut pour chaque voiture
	}
	return carSheet_;
}

bool carSheetHasBop()
{
	const CarData::Sheet &sheet = carSheet();
	return carSheetKnown_ && sheet.values.v[CarData::F_PS_M] != 0;
}

// Nom de la voiture si sa fiche est connue, sinon son code.
String carLabel()
{
	const CarData::Sheet &sheet = carSheet();
	if (carSheetKnown_ && sheet.name[0]) return sheet.name;
	return String("Car ") + currentCarCode;
}

// Ce que le HUD utilise aujourd'hui : transmission et regimes (ingenieur), reste de la fiche memorisee.
CarData::Values currentCarValues()
{
	selectEngineerCar();
	CarData::Values values = carSheet().values;
	values.v[CarData::F_DRIVE] = carDriveFromEngineer(engineer.drivetrain());
	values.v[CarData::F_RPM_TORQUE] = static_cast<uint16_t>(engineer.engineBand().torqueRpm);
	values.v[CarData::F_RPM_POWER] = static_cast<uint16_t>(engineer.engineBand().powerRpm);
	return values;
}

// Enregistre des valeurs : transmission et regimes chez l'ingenieur, le reste dans la fiche.
void applyCarValues(const CarData::Values &values, const CarData::Sheet &meta)
{
	selectEngineerCar();
	const RaceEngineer::Drivetrain drive = engineerDriveFromCar(values.v[CarData::F_DRIVE]);
	// Changer la transmission remet a zero les compteurs antiroulis : seulement si elle change.
	if (drive != RaceEngineer::DRIVE_UNKNOWN && drive != engineer.drivetrain())
		engineer.setDrivetrain(drive);
	const GearboxTrace::EngineBand &band = engineer.engineBand();
	if (values.v[CarData::F_RPM_TORQUE] != band.torqueRpm || values.v[CarData::F_RPM_POWER] != band.powerRpm)
		engineer.setEngineBand(values.v[CarData::F_RPM_TORQUE], values.v[CarData::F_RPM_POWER]);

	CarData::Sheet sheet = meta;
	sheet.carCode = currentCarCode;
	sheet.values = values;
	const CarData::Sheet &stored = carSheet();
	const bool unchanged = carSheetKnown_ && stored.group == sheet.group &&
		!strcmp(stored.version, sheet.version) && !strcmp(stored.name, sheet.name) &&
		!memcmp(&stored.values.v[CarData::FIRST_STORED_FIELD], &sheet.values.v[CarData::FIRST_STORED_FIELD],
			(CarData::FIELD_COUNT - CarData::FIRST_STORED_FIELD) * sizeof(uint16_t));
	if (!unchanged)
	{
		// En memoire vive dans tous les cas ; perdue au redemarrage si la flash refuse.
		if (!carData.save(sheet))
			startCarDataWarning("fiche non enregistree", "memoire de reglages pleine ?");
		carSheet_ = sheet;
		carSheetKnown_ = true;
	}
}

// Fiche arrivee du reseau : rien a faire, encart "recuperee" ou ecran d'ecart.
void handleIncomingCarSheet(const CarData::Sheet &incoming)
{
	if (incoming.carCode != currentCarCode) return;	// voiture changee entre-temps
	const CarData::Values current = currentCarValues();
	const bool known = carSheetKnown_;
	const CarData::Sheet meta = known ? carSheet() : incoming;

	if (!CarData::anyDifference(current, incoming.values))
	{
		const bool filled = CarData::anyNewField(current, incoming.values);
		// Memes valeurs : nouvelle version BoP retenue sans rien afficher.
		applyCarValues(CarData::merge(current, incoming.values, true), incoming);
		if (filled) startCarDataBanner(incoming);
		return;
	}
	if (carData.refused(incoming.carCode, incoming.values))
	{
		// Ecart deja refuse (NON) : on garde les valeurs actuelles, la fiche ne
		// remplit que ce qui est encore inconnu.
		applyCarValues(CarData::merge(current, incoming.values, false), meta);
		return;
	}
	carDataPendingSheet_ = incoming;
	carDataPendingCurrent_ = current;
	carDataPending_ = true;
}

// Une seule fois, a la premiere boucle (Wi-Fi connecte, memoire encore d'un seul
// tenant) : telechargement du catalogue des fiches, message sur l'ecran d'attente.
void ensureCarCatalog()
{
	if (carData.loadResult() != CarData::LOAD_NOT_DONE) return;
	tft.setTextDatum(MC_DATUM);
	tft.setTextColor(tft.color565(120, 120, 120), TFT_BLACK);
	tft.setTextPadding(SCREEN_WIDTH - 16);
	tft.drawString("Chargement des fiches voitures...", SCREEN_WIDTH / 2, CONNECTING_DIAGNOSTIC_Y + 28, 1);
	tft.setTextPadding(0);
	carData.loadCatalog();
	lastConnectingDiagnosticTime = 0;	// resultat affiche tout de suite
}

// Etat du catalogue pour l'ecran d'attente.
String carCatalogStatus() const
{
	switch (carData.loadResult())
	{
	case CarData::LOAD_OK:
		return String("fiches voitures : ") + static_cast<int>(carData.catalogCount()) +
			" (BoP " + carData.catalogVersion() + ")";
	case CarData::LOAD_NO_WIFI: return "fiches voitures : Wi-Fi deconnecte au demarrage";
	case CarData::LOAD_LOW_MEMORY: return "fiches voitures : memoire insuffisante au demarrage";
	case CarData::LOAD_FAILED:
		return String("fiches voitures : echec reseau (") + carData.lastHttpCode() + ")";
	case CarData::LOAD_UNREADABLE: return "fiches voitures : catalogue illisible";
	default: return "fiches voitures : pas encore chargees";
	}
}

// Retour en piste : fiche de la voiture prise dans le catalogue (sans reseau).
void offerCarSheet()
{
	if (carData.loadResult() != CarData::LOAD_OK)
	{
		// Signale une fois par mise sous tension que les fiches manquent.
		if (!carCatalogWarningShown_)
		{
			carCatalogWarningShown_ = true;
			startCarDataWarning("fiches voitures absentes", "redemarrer le HUD");
		}
		return;
	}
	CarData::Sheet sheet;
	if (carData.find(currentCarCode, sheet))	// pas de fiche (Gr.N) : rien a faire
		handleIncomingCarSheet(sheet);
}

// A chaque boucle : fin de l'encart, ecran d'ecart a l'arret.
void updateCarData()
{
	if (carDataBannerActive_ && millis() - carDataBannerStart_ >= CARDATA_BANNER_MS)
		endCarDataBanner();

	// Ecran d'ecart : voiture en piste, a l'arret, aucun autre ecran ouvert.
	if (carDataPending_ && previousGameRunning && !screenSleeping &&
		settingsScreen == SettingsScreen::Closed && currentSpeedKmh <= ENGINEER_STOPPED_KMH)
	{
		if (carDataPendingSheet_.carCode != currentCarCode)
		{
			carDataPending_ = false;	// voiture changee : la question ne vaut plus
			return;
		}
		if (carDataBannerActive_) endCarDataBanner();
		showSettingsScreen(SettingsScreen::CarSheet);
	}
}

// ---------------------------------------------------------------------------
// Encart de 3 s : "fiche recuperee" (bleu) ou empechement (orange)
// ---------------------------------------------------------------------------
void startCarDataBanner(const CarData::Sheet &sheet)
{
	showCarDataBanner(sheet.name, String("recuperee - BoP ") + sheet.version, false);
}

void startCarDataWarning(const String &line1, const String &line2)
{
	showCarDataBanner(line1, line2, true);
}

void showCarDataBanner(const String &line1, const String &line2, bool warning)
{
	// Dessine seulement avec le tableau de bord (au retour en piste, au prochain passage).
	snprintf(carDataBannerLine1_, sizeof(carDataBannerLine1_), "%.*s",
		CARDATA_BANNER_NAME_CHARS, line1.c_str());
	snprintf(carDataBannerLine2_, sizeof(carDataBannerLine2_), "%.*s",
		CARDATA_BANNER_NAME_CHARS, line2.c_str());
	carDataBannerWarning_ = warning;
	carDataBannerActive_ = true;
	carDataBannerNeedsDraw_ = true;
	carDataBannerStart_ = millis();
}

void endCarDataBanner()
{
	carDataBannerActive_ = false;
	if (settingsScreen != SettingsScreen::Closed || !previousGameRunning || screenSleeping)
		return;	// ecran redessine en entier a la fermeture des reglages / au reveil
	// Zone de l'encart effacee : rapport et vitesse redessines au prochain passage.
	tft.fillRect(CARDATA_BANNER_X, CARDATA_BANNER_Y, CARDATA_BANNER_WIDTH, CARDATA_BANNER_HEIGHT, TFT_BLACK);
	prevData.erase("radarGear");
	prevData.erase("radarSpeed");
}

// Appele apres le dessin du tableau de bord (wasRedrawn : ecran entierement redessine).
void drawCarDataBannerIfNeeded(bool wasRedrawn)
{
	if (!carDataBannerActive_ || (!carDataBannerNeedsDraw_ && !wasRedrawn)) return;
	carDataBannerNeedsDraw_ = false;
	// Rapport et vitesse effaces en entier (ils depassent de l'encart, et restent figes sinon).
	tft.fillRect(CENTER_COL_X + 36, 63, 88, 56, TFT_BLACK);
	tft.fillRect(CENTER_COL_X + 35, 121, 90, 39, TFT_BLACK);
	const uint16_t fill = carDataBannerWarning_ ? tft.color565(150, 70, 0) : tft.color565(18, 74, 104);
	tft.fillRoundRect(CARDATA_BANNER_X, CARDATA_BANNER_Y, CARDATA_BANNER_WIDTH, CARDATA_BANNER_HEIGHT, 7, fill);
	tft.drawRoundRect(CARDATA_BANNER_X, CARDATA_BANNER_Y, CARDATA_BANNER_WIDTH, CARDATA_BANNER_HEIGHT, 7, TFT_WHITE);
	tft.setTextDatum(MC_DATUM);
	tft.setTextColor(TFT_WHITE, fill);
	tft.drawString("FICHE VOITURE", RADAR_CENTER_X, CARDATA_BANNER_Y + 13, 2);
	tft.setTextColor(carDataBannerWarning_ ? TFT_WHITE : tft.color565(255, 218, 24), fill);
	tft.drawString(carDataBannerLine1_, RADAR_CENTER_X, CARDATA_BANNER_Y + 32, 1);
	tft.setTextColor(tft.color565(200, 200, 200), fill);
	tft.drawString(carDataBannerLine2_, RADAR_CENTER_X, CARDATA_BANNER_Y + 47, 1);
	tft.setTextDatum(TL_DATUM);
}

// ---------------------------------------------------------------------------
// Ecran d'ecart OUI / NON
// ---------------------------------------------------------------------------
void drawCarSheetScreen(int pressedButton)
{
	const uint16_t grey = tft.color565(140, 140, 140);
	const uint16_t amber = tft.color565(240, 170, 40);
	const CarData::Sheet &incoming = carDataPendingSheet_;
	const CarData::Values &current = carDataPendingCurrent_;

	tft.setTextDatum(ML_DATUM);
	tft.setTextColor(TFT_WHITE, TFT_BLACK);
	tft.drawString("FICHE VOITURE", ENG_TITLE_X, ENG_TITLE_Y, 4);
	tft.setTextColor(grey, TFT_BLACK);
	String name = incoming.name;
	if (!incoming.name[0]) name = String("Car ") + incoming.carCode;
	tft.drawString(name, ENG_CAR_X + 60, ENG_TITLE_Y, 2);
	tft.setTextColor(amber, TFT_BLACK);
	tft.drawString(String("Le site donne d'autres valeurs (BoP ") + incoming.version +
		"). Enregistrer ?", ENG_TITLE_X, CARDATA_INFO_Y, 2);

	tft.setTextColor(grey, TFT_BLACK);
	tft.drawString("ACTUEL", CARDATA_COL_CURRENT_X, CARDATA_HEADER_Y, 2);
	tft.drawString("NOUVEAU", CARDATA_COL_NEW_X, CARDATA_HEADER_Y, 2);
	for (int f = 0; f < CarData::FIELD_COUNT; ++f)
	{
		const int y = CARDATA_ROW_Y + f * CARDATA_ROW_STEP;
		const bool different = CarData::differs(current, incoming.values, f);
		tft.setTextColor(different ? amber : TFT_WHITE, TFT_BLACK);
		tft.drawString(CarData::fieldLabel(f), ENG_TITLE_X, y, 2);
		tft.setTextColor(different ? TFT_WHITE : grey, TFT_BLACK);
		tft.drawString(CarData::fieldText(f, current.v[f]), CARDATA_COL_CURRENT_X, y, 2);
		tft.setTextColor(different ? amber : grey, TFT_BLACK);
		tft.drawString(CarData::fieldText(f, incoming.values.v[f]), CARDATA_COL_NEW_X, y, 2);
	}

	drawSettingsButton(CARDATA_NO_X, ENG_BUTTON_Y, CARDATA_BUTTON_WIDTH, ENG_BUTTON_HEIGHT,
		"NON (garder l'actuel)", pressedButton == CARDATA_BUTTON_NO);
	drawSettingsButton(CARDATA_YES_X, ENG_BUTTON_Y, CARDATA_BUTTON_WIDTH, ENG_BUTTON_HEIGHT,
		"OUI (enregistrer)", pressedButton == CARDATA_BUTTON_YES, true);
	tft.setTextDatum(TL_DATUM);
}

int carSheetButtonAtTouch() const
{
	if (touchInside(CARDATA_NO_X, ENG_BUTTON_Y, CARDATA_BUTTON_WIDTH, ENG_BUTTON_HEIGHT))
		return CARDATA_BUTTON_NO;
	if (touchInside(CARDATA_YES_X, ENG_BUTTON_Y, CARDATA_BUTTON_WIDTH, ENG_BUTTON_HEIGHT))
		return CARDATA_BUTTON_YES;
	return -1;
}

void activateCarSheetButton(int button)
{
	if (button != CARDATA_BUTTON_NO && button != CARDATA_BUTTON_YES) return;
	carDataPending_ = false;
	if (carDataPendingSheet_.carCode == currentCarCode)
	{
		const bool yes = button == CARDATA_BUTTON_YES;
		const CarData::Values current = currentCarValues();
		if (yes)
		{
			carData.clearRefused(currentCarCode);
			applyCarValues(CarData::merge(current, carDataPendingSheet_.values, true), carDataPendingSheet_);
		}
		else
		{
			// NON : valeurs actuelles gardees, la fiche ne remplit que l'inconnu ;
			// la question ne revient que si le site change encore.
			carData.setRefused(currentCarCode, carDataPendingSheet_.values);
			const CarData::Sheet meta = carSheetKnown_ ? carSheet() : carDataPendingSheet_;
			applyCarValues(CarData::merge(current, carDataPendingSheet_.values, false), meta);
		}
	}
	closeSettings();
}

// ---------------------------------------------------------------------------
// Pastille BoP de l'ecran ingenieur : H / M / B, puissance, poids, poids sur l'AV
// ---------------------------------------------------------------------------
void drawEngineerCarInfo(int pressedButton)
{
	const uint16_t grey = tft.color565(140, 140, 140);
	if (!carSheetHasBop())
	{
		tft.setTextDatum(ML_DATUM);
		tft.setTextColor(grey, TFT_BLACK);
		tft.drawString(String("Car ") + engineer.carCode(), ENG_CAR_X, ENG_TITLE_Y, 2);
		return;
	}
	static const char *const bopLabels[CarData::BOP_COUNT] = {"H", "M", "B"};
	drawSettingsButton(ENG_BOP_BUTTON_X, ENG_DRIVE_BUTTON_Y, ENG_BOP_BUTTON_SIZE, ENG_BOP_BUTTON_SIZE,
		bopLabels[bopView_], pressedButton == ENG_BUTTON_BOP, true);
	const CarData::Values &values = carSheet().values;
	const int powerField = CarData::F_PS_H + 2 * bopView_;
	tft.setTextDatum(ML_DATUM);
	tft.setTextColor(TFT_WHITE, TFT_BLACK);
	tft.drawString(CarData::fieldText(powerField, values.v[powerField]), ENG_BOP_TEXT_X,
		ENG_DRIVE_BUTTON_Y + 5, 1);
	tft.drawString(CarData::fieldText(powerField + 1, values.v[powerField + 1]), ENG_BOP_TEXT_X,
		ENG_DRIVE_BUTTON_Y + 15, 1);
	tft.setTextColor(grey, TFT_BLACK);
	const uint16_t front = values.v[CarData::F_BALANCE];
	String frontText = "AV --";
	if (front) frontText = String("AV ") + front + "%";
	tft.drawString(frontText, ENG_BOP_TEXT_X, ENG_DRIVE_BUTTON_Y + 25, 1);
}

// Version const (appelee pendant le toucher) : la fiche a ete relue au dessin de l'ecran.
bool touchInsideEngineerBop() const
{
	const bool hasBop = carSheetKnown_ && carSheetCode_ == currentCarCode &&
		carSheet_.values.v[CarData::F_PS_M] != 0;
	return hasBop &&
		touchInside(ENG_BOP_BUTTON_X, ENG_DRIVE_BUTTON_Y, ENG_BOP_BUTTON_SIZE, ENG_BOP_BUTTON_SIZE);
}

void cycleEngineerBop()
{
	bopView_ = static_cast<uint8_t>((bopView_ + 1) % CarData::BOP_COUNT);
}
