// 11/11/2026 15:45 - Braquage en trop : Y/N separe hors limite / a la limite d'adherence (acceleration laterale v x lacet, par tranche de vitesse) et temps passe a ajouter du braquage sans gain d'acceleration laterale
// 30/10/2026 15:28 - Cumuls de session par phase et par tranche de vitesse (lent / rapide) pour l'ingenieur de course ; reset() ne touche plus qu'aux moyennes glissantes, resetSession() remet les cumuls a zero
// 25/10/2026 20:50 - reset() : moyennes remises a zero a chaque nouvelle session (voiture qui revient en piste, nouvelle course) pour ne plus afficher les valeurs de la session precedente
// 25/10/2026 14:45 - Phase d'entree separee en F (freinage : repartition de freinage + DGL Decel) et L (lever de pied : DGL Decel seul) -> 4 lignes
// 23/10/2026 15:05 - Seuils ajustables (virage, phases, moyennes, couleurs) deplaces dans include/tuning.h
// 23/10/2026 00:06 - Affichage par phase de virage (entree / milieu / sortie) : equilibre Y/N et blocage du differentiel arriere R/F, moyennes glissantes ; trace brute conservee sur le port serie
// 21/10/2026 10:51 - Trace du comportement (sous/survirage, ecarts de vitesse des roues) pour aider au reglage du DGL : 3 lignes pour le HUD + trace serie [HDL]
#pragma once

#include <Arduino.h>
#include <math.h>
#include "tuning.h"

// Trace serie [HDL] (toutes les donnees brutes) a HANDLING_SERIAL_PERIOD_MS.
#ifndef DASHBOARD_HANDLING_DEBUG
#define DASHBOARD_HANDLING_DEBUG 0
#endif

// Analyse du comportement en virage pour aider au reglage du DGL.
//
// Signaux (valides en jeu le 22/10/2026) :
//  - Y : lacet mesure, angularVelocity[HANDLING_YAW_AXIS] (rad/s, positif a gauche)
//  - N : lacet d'une voiture neutre = v x tan(braquage) / empattement (meme signe que Y)
//  - F, R : ecart de vitesse gauche - droite des roues avant / arriere (km/h)
//
// Indicateurs, calcules uniquement en virage :
//  - Y/N : equilibre. < HANDLING_UNDERSTEER_RATIO : sous-virage,
//          > HANDLING_OVERSTEER_RATIO (ou negatif = contre-braquage) : survirage.
//  - R/F : blocage du differentiel arriere, valable pour une PROPULSION (l'avant,
//          non moteur, roule librement et donne l'ecart naturel du virage).
//          1 = arriere libre, 0 = arriere bloque, negatif = patinage de la roue
//          interieure.
//
// Chaque indicateur est moyenne par phase, selon les pedales :
//  - F (freinage)      : frein                        -> repartition de freinage + DGL "Decel"
//  - L (lever de pied) : ni frein ni accelerateur     -> DGL "Decel" seul (temoin de F)
//  - M (milieu)        : accelerateur partiel, sans frein -> reglage DGL "Initial"
//  - S (sortie)        : accelerateur franc, sans frein   -> reglage DGL "Accel"
// Comparer F et L separe l'effet de la repartition de freinage de celui du DGL :
// F en sous-virage et L neutre -> freinage trop sur l'avant, pas le DGL.
// La moyenne est glissante (exponentielle) sur environ HANDLING_AVERAGE_TIME_S
// secondes de virage cumule dans la phase : elle suit un changement de reglage
// sans attendre la fin du tour.
//
// Affichage : une ligne par phase, "F 0.92 +0.10" (phase, Y/N, R/F), figee
// HANDLING_DISPLAY_PERIOD_MS pour rester lisible ; "--" tant qu'il n'y a pas
// assez de donnees.
//
// En plus des moyennes glissantes, chaque echantillon alimente des cumuls de
// session (moyenne ponderee par le temps, sans oubli), separes en virages lents
// et rapides (ENGINEER_FAST_KMH). Ils servent a l'ingenieur de course et ne sont
// remis a zero que par resetSession() : retour en piste ou bouton RAZ.
class HandlingTrace
{
public:
	static constexpr int HANDLING_YAW_AXIS = 1;	// GT7: axe Y vertical (confirme en jeu)
	static constexpr uint32_t HANDLING_DISPLAY_PERIOD_MS = 200;
	static constexpr uint32_t HANDLING_SERIAL_PERIOD_MS = 100;
	static constexpr float HANDLING_MIN_SPEED_MS = 2.0f;	// en dessous: lacet neutre non calcule
	static constexpr uint32_t HANDLING_MAX_STEP_MS = 100;	// trou de telemetrie ignore

	// Seuils de detection, de phase, de moyenne et de couleur : voir include/tuning.h.

	enum Phase : uint8_t { PHASE_BRAKE, PHASE_LIFT, PHASE_MID, PHASE_EXIT, PHASE_COUNT };
	enum Tendency : int8_t { TENDENCY_NONE = -2, TENDENCY_UNDER = -1, TENDENCY_NEUTRAL = 0, TENDENCY_OVER = 1 };
	enum SpeedBand : uint8_t { BAND_SLOW, BAND_FAST, BAND_COUNT };

	// Cumul sur la session : moyenne ponderee par le temps de virage.
	struct SessionStat
	{
		float timeS = 0.0f;
		float weightedSum = 0.0f;

		void add(float sample, float dtS)
		{
			timeS += dtS;
			weightedSum += sample * dtS;
		}
		float mean() const { return timeS > 0.0f ? weightedSum / timeS : NAN; }
		SessionStat operator+(const SessionStat &other) const
		{
			SessionStat sum;
			sum.timeS = timeS + other.timeS;
			sum.weightedSum = weightedSum + other.weightedSum;
			return sum;
		}
	};

	// Cumuls d'une phase : equilibre Y/N et blocage R/F, par tranche de vitesse.
	struct SessionPhase
	{
		SessionStat balance[BAND_COUNT];
		SessionStat lock[BAND_COUNT];

		SessionStat totalBalance() const { return balance[BAND_SLOW] + balance[BAND_FAST]; }
		SessionStat totalLock() const { return lock[BAND_SLOW] + lock[BAND_FAST]; }
	};

	struct Input
	{
		float speedMs;
		const float *angularVelocity;	// [3] rad/s
		const float *wheelSteeringAngle;	// [2] rad, gauche puis droite
		float wheelBase;	// m
		const float *wheelRps;	// [4] rad/s, AVG AVD ARG ARD
		const float *tyreRadius;	// [4] m
		int throttlePercent;
		int brakePercent;
	};

	String lines[PHASE_COUNT] = {"F --   --", "L --   --", "M --   --", "S --   --"};
	Tendency tendency[PHASE_COUNT] = {TENDENCY_NONE, TENDENCY_NONE, TENDENCY_NONE, TENDENCY_NONE};

	// Nouvelle session ou nouvelle course : on oublie les moyennes glissantes, toutes
	// les lignes repassent a "--". Les cumuls de session ne sont pas touches.
	void reset()
	{
		for (int p = 0; p < PHASE_COUNT; ++p)
		{
			balance_[p] = Average();
			lock_[p] = Average();
		}
		lastSample_ = 0;
		refreshLines();
	}

	// Braquage : equilibre hors limite et a la limite d'adherence, et temps passe a
	// braquer davantage sans gagner d'acceleration laterale (pneus avant satures).
	// La limite est l'acceleration laterale maximale de la session, par tranche de
	// vitesse (l'appui aero l'augmente en virage rapide).
	struct SteeringStats
	{
		SessionStat linearBalance;	// acceleration laterale < STEER_LINEAR_RATIO x limite
		SessionStat limitBalance;	// acceleration laterale >= STEER_LIMIT_RATIO x limite
		float limitTimeS = 0.0f;
		float overdriveTimeS = 0.0f;	// a la limite, braquage qui augmente sans gain

		// Part du temps a la limite passee a braquer en trop (NAN si trop peu de donnees).
		float overdrivePercent() const
		{
			return limitTimeS >= ENGINEER_MIN_TIME_S ? 100.0f * overdriveTimeS / limitTimeS : NAN;
		}
	};

	// Cumuls de session remis a zero (nouvelle session, RAZ de l'ingenieur de course).
	void resetSession()
	{
		for (int p = 0; p < PHASE_COUNT; ++p)
			session_[p] = SessionPhase();
		steering_ = SteeringStats();
		for (int b = 0; b < BAND_COUNT; ++b)
			maxLatAccel_[b] = 0.0f;
		latAccel_ = 0.0f;
		windowStart_ = 0;
	}

	const SteeringStats &steering() const { return steering_; }

	const SessionPhase &sessionPhase(int phase) const { return session_[phase]; }

	void update(const Input &in, uint32_t now)
	{
		const float yaw = in.angularVelocity[HANDLING_YAW_AXIS];
		const float steer = 0.5f * (in.wheelSteeringAngle[0] + in.wheelSteeringAngle[1]);
		const bool neutralValid = in.wheelBase > 0.5f && in.speedMs >= HANDLING_MIN_SPEED_MS;
		const float neutralYaw = neutralValid
			? in.speedMs * tanf(steer) / in.wheelBase
			: NAN;

		float wheelKmh[4];
		for (int i = 0; i < 4; ++i)
			wheelKmh[i] = fabsf(in.wheelRps[i] * in.tyreRadius[i]) * 3.6f;
		const float frontDiff = wheelKmh[0] - wheelKmh[1];
		const float rearDiff = wheelKmh[2] - wheelKmh[3];

		accumulate(in, yaw, neutralYaw, frontDiff, rearDiff, now);

		if (now - lastDisplay_ >= HANDLING_DISPLAY_PERIOD_MS)
		{
			lastDisplay_ = now;
			refreshLines();
		}

#if DASHBOARD_HANDLING_DEBUG
		if (now - lastSerial_ >= HANDLING_SERIAL_PERIOD_MS)
		{
			lastSerial_ = now;
			Serial.printf("[HDL] v=%.1f acc=%d frein=%d brq=%+.3f/%+.3f L=%.3f "
				"av=%+.3f/%+.3f/%+.3f lacetN=%+.3f roues=%.1f/%.1f/%.1f/%.1f\n",
				in.speedMs * 3.6f, in.throttlePercent, in.brakePercent,
				in.wheelSteeringAngle[0], in.wheelSteeringAngle[1], in.wheelBase,
				in.angularVelocity[0], in.angularVelocity[1], in.angularVelocity[2],
				neutralYaw, wheelKmh[0], wheelKmh[1], wheelKmh[2], wheelKmh[3]);
		}
#endif
	}

private:
	struct Average
	{
		float value = 0.0f;
		float weightS = 0.0f;	// temps de virage cumule (plafonne), 0 = aucune donnee

		void add(float sample, float dtS)
		{
			weightS = min(weightS + dtS, HANDLING_AVERAGE_TIME_S);
			// Au debut, la moyenne est arithmetique ; ensuite exponentielle de
			// constante de temps HANDLING_AVERAGE_TIME_S.
			value += (sample - value) * (dtS / weightS);
		}
		bool valid() const { return weightS >= HANDLING_MIN_SAMPLE_TIME_S; }
	};

	static Phase phaseOf(const Input &in)
	{
		if (in.brakePercent >= HANDLING_BRAKE_MIN_PERCENT)
			return PHASE_BRAKE;
		if (in.throttlePercent <= HANDLING_LIFT_MAX_THROTTLE_PERCENT)
			return PHASE_LIFT;
		if (in.throttlePercent >= HANDLING_EXIT_MIN_THROTTLE_PERCENT)
			return PHASE_EXIT;
		return PHASE_MID;
	}

	void accumulate(const Input &in, float yaw, float neutralYaw,
		float frontDiff, float rearDiff, uint32_t now)
	{
		const uint32_t stepMs = lastSample_ == 0 ? 0 : now - lastSample_;
		lastSample_ = now;
		if (stepMs == 0 || stepMs > HANDLING_MAX_STEP_MS)
			return;
		if (!isfinite(neutralYaw) || fabsf(neutralYaw) < HANDLING_MIN_NEUTRAL_YAW)
			return;	// ligne droite ou trop lent

		const float dtS = stepMs / 1000.0f;
		const Phase phase = phaseOf(in);
		const SpeedBand band = in.speedMs * 3.6f >= ENGINEER_FAST_KMH ? BAND_FAST : BAND_SLOW;
		// Ratio borne pour qu'un echantillon aberrant (choc, vibreur) ne domine pas.
		const float balance = constrain(yaw / neutralYaw, -2.0f, 3.0f);
		balance_[phase].add(balance, dtS);
		session_[phase].balance[band].add(balance, dtS);
		accumulateSteering(in, yaw, balance, band, dtS, now);
		if (fabsf(frontDiff) >= HANDLING_MIN_FRONT_DIFF_KMH)
		{
			const float lock = constrain(rearDiff / frontDiff, -3.0f, 3.0f);
			lock_[phase].add(lock, dtS);
			session_[phase].lock[band].add(lock, dtS);
		}
	}

	// Braquage en trop : acceleration laterale lissee (v x lacet), comparee a la
	// limite de la tranche de vitesse ; par fenetre de STEER_WINDOW_MS, a la limite,
	// un braquage qui augmente sans que l'acceleration laterale augmente = en trop.
	void accumulateSteering(const Input &in, float yaw, float balance, SpeedBand band, float dtS,
		uint32_t now)
	{
		const float sample = fabsf(in.speedMs * yaw);
		latAccel_ += (sample - latAccel_) * min(1.0f, dtS / STEER_LAT_ACCEL_TAU_S);
		float &limit = maxLatAccel_[band];
		limit = max(limit, latAccel_);
		if (limit <= 0.0f) return;
		const float steer = fabsf(0.5f * (in.wheelSteeringAngle[0] + in.wheelSteeringAngle[1]));
		const bool atLimit = latAccel_ >= STEER_LIMIT_RATIO * limit;
		if (latAccel_ < STEER_LINEAR_RATIO * limit)
			steering_.linearBalance.add(balance, dtS);
		else if (atLimit)
		{
			steering_.limitBalance.add(balance, dtS);
			steering_.limitTimeS += dtS;
		}

		if (windowStart_ == 0 || !atLimit)
		{
			// Fenetre ouverte seulement a la limite.
			windowStart_ = atLimit ? now : 0;
			windowSteer_ = steer;
			windowLatAccel_ = latAccel_;
			return;
		}
		if (now - windowStart_ < STEER_WINDOW_MS) return;
		if (steer - windowSteer_ >= STEER_MIN_INCREASE_RAD &&
			latAccel_ - windowLatAccel_ <= STEER_MAX_GAIN_RATIO * limit)
			steering_.overdriveTimeS += (now - windowStart_) / 1000.0f;
		windowStart_ = now;
		windowSteer_ = steer;
		windowLatAccel_ = latAccel_;
	}

	void refreshLines()
	{
		static const char phaseNames[PHASE_COUNT] = {'F', 'L', 'M', 'S'};
		for (int p = 0; p < PHASE_COUNT; ++p)
		{
			char balance[8];
			char lock[8];
			if (balance_[p].valid())
				snprintf(balance, sizeof(balance), "%.2f", balance_[p].value);
			else
				snprintf(balance, sizeof(balance), "--  ");
			if (lock_[p].valid())
				snprintf(lock, sizeof(lock), "%+.2f", lock_[p].value);
			else
				snprintf(lock, sizeof(lock), "--");
			char buffer[24];
			snprintf(buffer, sizeof(buffer), "%c %s %s", phaseNames[p], balance, lock);
			lines[p] = buffer;

			if (!balance_[p].valid())
				tendency[p] = TENDENCY_NONE;
			else if (balance_[p].value < 0.0f || balance_[p].value > HANDLING_OVERSTEER_RATIO)
				tendency[p] = TENDENCY_OVER;
			else if (balance_[p].value < HANDLING_UNDERSTEER_RATIO)
				tendency[p] = TENDENCY_UNDER;
			else
				tendency[p] = TENDENCY_NEUTRAL;
		}
	}

	Average balance_[PHASE_COUNT];
	Average lock_[PHASE_COUNT];
	SessionPhase session_[PHASE_COUNT];
	SteeringStats steering_;
	float maxLatAccel_[BAND_COUNT] = {0.0f, 0.0f};	// limite d'adherence de la session (m/s2)
	float latAccel_ = 0.0f;	// acceleration laterale lissee (m/s2)
	uint32_t windowStart_ = 0;	// fenetre de detection du braquage en trop
	float windowSteer_ = 0.0f;
	float windowLatAccel_ = 0.0f;
	uint32_t lastSample_ = 0;
	uint32_t lastDisplay_ = 0;
	uint32_t lastSerial_ = 0;
};
