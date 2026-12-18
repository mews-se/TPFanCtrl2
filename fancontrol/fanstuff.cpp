// --------------------------------------------------------------
//
//  Thinkpad Fan Control
//
// --------------------------------------------------------------
//
//	This program and source code is in the public domain.
//
//	The author claims no copyright, copyleft, license or
//	whatsoever for the program itself (with exception of
//	WinIO driver).  You may use, reuse or distribute it's 
//	binaries or source code in any desired way or form,  
//	Useage of binaries or source shall be entirely and 
//	without exception at your own risk. 
// 
// --------------------------------------------------------------

#include "_prec.h"
#include "fancontrol.h"
#include "tools.h"
#include "portaccess.h"
#include "sharedstate.h"

extern bool g_clientMode;

constexpr auto TP_ECOFFSET_FAN		  = (char)0x2F;    // 1 byte (binary xyzz zzz);
constexpr auto TP_ECOFFSET_FANSPEED	  = (char)0x84;    // 16 bit word, lo/hi byte;
constexpr auto TP_ECOFFSET_TEMP0	  = (char)0x78;	 // 8 temp sensor bytes from here;
constexpr auto TP_ECOFFSET_TEMP1	  = (char)0xC0;	 // 4 temp sensor bytes from here;
constexpr auto TP_ECOFFSET_FAN_SWITCH = (char)0x31;
constexpr auto TP_ECOFFSET_FUNCREV	  = (char)0xEF;    // EC functional revision
constexpr auto TP_ECVALUE_SELFAN1	  = (char)0x0000;
constexpr auto TP_ECVALUE_SELFAN2	  = (char)0x0001;

//-------------------------------------------------------------------------
//  level in the manual box: decimal, 0x.. or x'.., a label may follow
//  after a space as in "0x40 (max)"; -1 for anything else
//-------------------------------------------------------------------------
static int ParseFanLevel(const char* text) {
	const char* digits = text;
	int base = 0;

	if (text[0] == 'x' && text[1] == '\'') {
		digits = text + 2;
		base = 16;
	}

	char* end;
	long level = strtol(digits, &end, base);
	if (end == digits || (*end && *end != ' ') || level < 0 || level > 255)
		return -1;

	return (int)level;
}

//-------------------------------------------------------------------------
//  switch fan according to settings
//-------------------------------------------------------------------------
bool FANCONTROL::HandleData(void) {
	char obuf[256] = "",
		 obuf2[128] = "",
		 templist[256] = "",
		 templist2[512],
		 manlevel[16] = "",
		 title2[128] = "";
	int i, maxtemp, imaxtemp;
	bool ok = 0;

	//
	// determine highest temp.
	//

	// build a list of sensors to ignore, separated by "|", e.g. "|XC1|BAT|CPU|"
	char what[16], list[128];
	sprintf_s(list, sizeof(list), "|%s|", this->IgnoreSensors);
	for (i = 0; list[i] != '\0'; i++) {
		if (list[i] == ',')
			list[i] = '|';
	}

	maxtemp = 0;
	imaxtemp = 0;
	int senstemp;
	for (i = 0; i < 12; i++) {
		sprintf_s(what, sizeof(what), "|%s|", this->State.SensorName[i]); // name (e.g. "|CPU|") to match against list above

		if (this->State.Sensors[i] != 0x80 && this->State.Sensors[i] != 0x00 && strstr(list, what) == 0) {
			int isens = this->State.Sensors[i];

			// a register that keeps jumping between the same two values holds no
			// temperature. A real sensor never repeats the exact endpoints of a
			// twenty degree leap, so three identical round trips quarantine it.
			if (this->ErraticSensorGuard) {
				int prev = this->SensorPrev[i];
				if (prev && !this->SensorErratic[i] && abs(isens - prev) >= 20) {
					int lo = __min(prev, isens), hi = __max(prev, isens);
					if (lo == this->SensorJumpLo[i] && hi == this->SensorJumpHi[i]) {
						if (++this->SensorFlaps[i] >= 3) {
							this->SensorErratic[i] = 1;
							if (!g_clientMode) {
								char ebuf[96];
								sprintf_s(ebuf, sizeof(ebuf), "Sensor %s jumps between %d and %d, ignoring it",
									this->State.SensorName[i], lo, hi);
								this->Trace(ebuf);
							}
						}
					}
					else {
						this->SensorJumpLo[i] = lo;
						this->SensorJumpHi[i] = hi;
						this->SensorFlaps[i] = 1;
					}
				}
				this->SensorPrev[i] = isens;

				if (this->SensorErratic[i])
					continue;
			}

			int ioffs = this->SensorOffset[i].offs;

			// do not apply offset if inside of temp range
			int calcTemp = isens - SensorOffset[i].offs;
			if (isens >= SensorOffset[i].hystMin && isens <= SensorOffset[i].hystMax)
				ioffs = 0;

			if (ShowBiasedTemps)
				senstemp = isens - ioffs;
			else
				senstemp = isens;

			if (senstemp < 128) {
				maxtemp = __max(senstemp, maxtemp);
				if (maxtemp <= senstemp)
					imaxtemp = i;
			}
		}
	}

	this->MaxTemp = maxtemp;
	this->iMaxTemp = imaxtemp;

	//
	// update dialog elements
	//

	// title string (for minimized window)
	if (Fahrenheit)
		sprintf_s(title2, sizeof(title2), "%d° F", this->MaxTemp * 9 / 5 + 32);
	else
		sprintf_s(title2, sizeof(title2), "%d° C", this->MaxTemp);

	// display fan state
	int fanctrl = this->State.FanCtrl;
	fanctrl2 = fanctrl;

	if (this->SlimDialog == 1) {
		sprintf_s(obuf2, sizeof(obuf2), "Fan %d ", fanctrl);
		if (fanctrl & 0x80) {
			if (!(SlimDialog && StayOnTop))
				strcat_s(obuf2, sizeof(obuf2), "(= BIOS)");
			strcat_s(title2, sizeof(title2), " Default Fan");
		}
		else {
			if (!(SlimDialog && StayOnTop))
				sprintf_s(obuf2 + strlen(obuf2), sizeof(obuf2) - strlen(obuf2), " Non Bios");
			sprintf_s(title2 + strlen(title2), sizeof(title2) - strlen(title2), " Fan %d (%s)", (fanctrl & 0x40) ? 64 : fanctrl & 0x3F, this->CurrentModeFromDialog() == 2 ? "Smart" : "Fixed");
		}
	}
	else {
		sprintf_s(obuf2, sizeof(obuf2), "0x%02x (", fanctrl);
		if (fanctrl & 0x80) {
			strcat_s(obuf2, sizeof(obuf2), "BIOS Controlled)");
			strcat_s(title2, sizeof(title2), " Default Fan");
		}
		else {
			sprintf_s(obuf2 + strlen(obuf2), sizeof(obuf2) - strlen(obuf2), "Fan Level %d, Non Bios)", (fanctrl & 0x40) ? 64 : fanctrl & 0x3F);
			sprintf_s(title2 + strlen(title2), sizeof(title2) - strlen(title2), " Fan %d (%s)", (fanctrl & 0x40) ? 64 : fanctrl & 0x3F, this->CurrentModeFromDialog() == 2 ? "Smart" : "Fixed");
		}
	}

	::SetDlgItemText(this->hwndDialog, 8100, obuf2);

	strcpy_s(this->Title2, sizeof(this->Title2), title2);

	// display fan speeds
	this->lastfan1speed = this->fan1speed;
	this->fan1speed = (this->State.Fan1SpeedHi << 8) | this->State.Fan1SpeedLo;
	if (this->fan1speed > 0x1fff)
		fan1speed = lastfan1speed;

	this->lastfan2speed = this->fan2speed;
	this->fan2speed = (this->State.Fan2SpeedHi << 8) | this->State.Fan2SpeedLo;
	if (this->fan2speed > 0x1fff)
		fan2speed = lastfan2speed;

	if(SingleFan)
		sprintf_s(obuf2, sizeof(obuf2), "%d RPM", this->fan1speed);
	else
		sprintf_s(obuf2, sizeof(obuf2), "%d/%d RPM", this->fan1speed, this->fan2speed);

	::SetDlgItemText(this->hwndDialog, 8102, obuf2);

	// display temperature list
	if (Fahrenheit)
		sprintf_s(obuf2, sizeof(obuf2), "%d° F", this->MaxTemp * 9 / 5 + 32);
	else
		sprintf_s(obuf2, sizeof(obuf2), "%d° C", this->MaxTemp);

	::SetDlgItemText(this->hwndDialog, 8103, obuf2);

	strcpy_s(templist2, sizeof(templist2), "");

	for (i = 0; i < 12; i++) {
		int temp = this->State.Sensors[i];

		if (temp != 0 && temp < 128) {
			if (Fahrenheit)
				sprintf_s(obuf2, sizeof(obuf2), "%d° F", temp * 9 / 5 + 32);
			else
				sprintf_s(obuf2, sizeof(obuf2), "%d° C", temp);

			if (SlimDialog && StayOnTop)
				sprintf_s(templist2 + strlen(templist2), sizeof(templist2) - strlen(templist2), "%d %s %s", i + 1, this->State.SensorName[i], obuf2);
			else
				sprintf_s(templist2 + strlen(templist2), sizeof(templist2) - strlen(templist2), "%d %s %s (0x%02x)", i + 1, this->State.SensorName[i], obuf2, this->State.SensorAddr[i]);

			strcat_s(templist2, sizeof(templist2), "\r\n");
		}
		else {
			if (this->ShowAll == 1) {
				sprintf_s(obuf2, sizeof(obuf2), "n/a");

				size_t strlen_templist = strlen_s(templist2, sizeof(templist2));

				if (SlimDialog && StayOnTop)
					sprintf_s(templist2 + strlen_templist, sizeof(templist2) - strlen_templist, "%d %s %s", i + 1, this->State.SensorName[i], obuf2);
				else
					sprintf_s(templist2 + strlen_templist, sizeof(templist2) - strlen_templist, "%d %s %s (0x%02x)", i + 1, this->State.SensorName[i], obuf2, this->State.SensorAddr[i]);

				strcat_s(templist2, sizeof(templist2), "\r\n");
			}
		}
	}

	if (SlimDialog)
		::SetDlgItemText(this->hwndDialog, 8101, templist2);
	else
		this->UpdateTempDisplay();

	this->icontemp = this->State.Sensors[iMaxTemp];

	// compact single line status (combined)
	strcpy_s(templist, sizeof(templist), "");

	if (Fahrenheit) {
		for (i = 0; i < 12; i++) {
			if (this->State.Sensors[i] < 128) {
				if (this->State.Sensors[i] != 0)
					sprintf_s(templist + strlen(templist), sizeof(templist) - strlen(templist), "%d;", this->State.Sensors[i] * 9 / 5 + 32);
				else
					sprintf_s(templist + strlen(templist), sizeof(templist) - strlen(templist), "%d;", 0);
			}
			else {
				strcat_s(templist, sizeof(templist), "0;");
			}
		}
	}
	else {
		for (i = 0; i < 12; i++) {
			if (this->State.Sensors[i] != 128) {
				sprintf_s(templist + strlen(templist), sizeof(templist) - strlen(templist), "%d; ", this->State.Sensors[i]);
			}
			else {
				strcat_s(templist, sizeof(templist), "0; ");
			}
		}
	}

	templist[strlen(templist) - 1] = '\0';

	if (Fahrenheit)
		sprintf_s(CurrentStatus, sizeof(CurrentStatus), "Fan: 0x%02x / Switch: %d° F (%s)", State.FanCtrl, MaxTemp * 9 / 5 + 32, templist);
	else
		sprintf_s(CurrentStatus, sizeof(CurrentStatus), "Fan: 0x%02x / Switch: %d° C (%s)", State.FanCtrl, MaxTemp, templist);

	// display fan speed

	if (fan1speed > 0x1fff)
		fan1speed = lastfan1speed;
	if (fan2speed > 0x1fff)
		fan2speed = lastfan2speed;
	sprintf_s(obuf2, sizeof(obuf2), "%d/%d", this->fan1speed, this->fan2speed);

	sprintf_s(CurrentStatuscsv, sizeof(CurrentStatuscsv), "%s %s; %d; %d; ", templist, obuf2, State.FanCtrl, MaxTemp);

	::SetDlgItemText(this->hwndDialog, 8112, this->CurrentStatus);

	//
	// handle fan control according to mode
	//

	// everything below writes the fan register, which a client never does
	this->ShowAllFromDialog();
	if (g_clientMode)
		return true;

	// a client leaves the user's choice here for the engine to act on
	FCSHARED* shared = SharedState();
	if (shared && shared->cmdSeq != this->LastCmdSeq) {
		this->LastCmdSeq = shared->cmdSeq;

		if (shared->cmdSmart == 0 || shared->cmdSmart == 1)
			this->SwitchSmartLevel(shared->cmdSmart);
		else if (shared->cmdMode >= 1 && shared->cmdMode <= 3) {
			if (shared->cmdMode == 3) {
				// any local process can write the section, so take no more
				// than the field and end the text here
				char level[sizeof(shared->cmdLevelText)];
				memcpy(level, shared->cmdLevelText, sizeof(level) - 1);
				level[sizeof(level) - 1] = '\0';

				// an empty box is no level, keep the one the engine has
				if (level[0])
					::SetDlgItemText(this->hwndDialog, 8310, level);
			}
			this->ModeToDialog(shared->cmdMode);
		}
	}

	this->CurrentModeFromDialog();

	if (shared) {
		shared->ackSeq = this->LastCmdSeq;
		shared->mode = this->CurrentMode;
		shared->smartLevel = this->IndSmartLevel;
		shared->fanCtrl = (unsigned char)this->State.FanCtrl;
		shared->fan1lo = (unsigned char)this->State.Fan1SpeedLo;
		shared->fan1hi = (unsigned char)this->State.Fan1SpeedHi;
		shared->fan2lo = (unsigned char)this->State.Fan2SpeedLo;
		shared->fan2hi = (unsigned char)this->State.Fan2SpeedHi;
		for (i = 0; i < 12; i++)
			shared->sensors[i] = (unsigned char)this->State.Sensors[i];
		::InterlockedIncrement(&shared->stateSeq);
	}

	switch (this->CurrentMode) {

	case 1: // BIOS
		if (this->PreviousMode != this->CurrentMode) {
			sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Change Mode from ");

			if (this->PreviousMode == 1)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "BIOS->");
			if (this->PreviousMode == 2)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Smart->");
			if (this->PreviousMode == 3)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Manual->");

			if (this->CurrentMode == 1)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "BIOS, setting fan speed");
			if (this->CurrentMode == 2)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Smart, recalculate fan speed");
			if (this->CurrentMode == 3)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Manual, setting fan speed");

			this->Trace(obuf);
		}

		if (!this->FansAt(0x80))
			ok = this->SetFan("BIOS", 0x80);
		break;

	case 2: // Smart
		this->SmartControl();
		break;

	case 3: // Manual
		if (this->PreviousMode != this->CurrentMode) {
			sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Change Mode from ");

			if (this->PreviousMode == 1)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "BIOS->");
			if (this->PreviousMode == 2)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Smart->");
			if (this->PreviousMode == 3)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Manual->");

			if (this->CurrentMode == 1)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "BIOS, setting fan speed");
			if (this->CurrentMode == 2)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Smart, recalculate fan speed");
			if (this->CurrentMode == 3)
				sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Manual, setting fan speed");

			this->Trace(obuf);
		}

		if (SlimDialog)
				::GetDlgItemText(this->hwndDialog, 8310, manlevel, sizeof(manlevel));
			else
				::GetWindowTextA(::GetDlgItem(this->hwndDialog, 8310), manlevel, sizeof(manlevel));

		int speedVal = ParseFanLevel(manlevel);

		if (speedVal >= 0) {
			// same staircase as smart mode: run 7 regulated until the fan is
			// spun up, then disengage for the last few hundred rpm
			if (speedVal == 64 && this->State.FanCtrl != 64 && !this->FanSpunUp())
				speedVal = 7;

			if (!this->FansAt(speedVal))
				ok = this->SetFan("Manual", speedVal);
			else
				ok = true;
		}

		break;
	}

	this->PreviousMode = this->CurrentMode;

	if (this->CurrentMode == 3 && this->MaxTemp > this->ManModeExitInternal)
		this->CurrentMode = 2;

	return ok;
}

//-------------------------------------------------------------------------
//  smart fan control depending on temperature
//-------------------------------------------------------------------------
void FANCONTROL::SmartControl(void) {
	char obuf[256] = "";
	int i, newfanctrl = -1, levelIndex = -1, fanctrl = this->State.FanCtrl;

	// no sane reading, e.g. an EC that returns zeros right after resume
	if (this->MaxTemp <= 0 || this->MaxTemp > 110) {
		if (!this->FansAt(0x80))
			this->SetFan("No valid temperature", 0x80);
		return;
	}

	if (this->PreviousMode == 1) {
		sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Change Mode from BIOS->");
		sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Smart, recalculate fan speed");
		this->Trace(obuf);
	}

	if (this->PreviousMode == 3) {
		sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Change Mode from Manual->");
		sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Smart, recalculate fan speed");
		this->Trace(obuf);
	}

	//i         Temp Fan Hup Hdown 
	//0 Level = 50   0   0   0 
	//1 Level = 60   1   0   5 <--- means, when going down switch to this level at 55
	//2 Level = 70   2   0   0 
	//3 Level = 80   4   5   0 <--- means, when going up, switch this level at 85
	//4 Level = 90   7   0   0 
	//5 Level = 95   64  0   0 
	//6 Level = 105 128  0   0 

	if ((fanctrl > 7 && (fanctrl != 64 || !Lev64Norm)) || this->PreviousMode == 3 || this->PreviousMode == 1) {
		fanctrl = 0;
		levelIndex = 0;
		newfanctrl = 0;
	}

	// Check for fan speed ramp upwards
	for (i = 0; this->SmartLevels[i].temp != -1; i++) {
		if (this->MaxTemp >= this->SmartLevels[i].temp + this->SmartLevels[i].hystUp && this->SmartLevels[i].fan >= fanctrl) {
			newfanctrl = this->SmartLevels[i].fan;
			levelIndex = i;
		}
	}

	// Check for fan speed ramp downwards
	if (newfanctrl == -1) {
		for (i = 0; this->SmartLevels[i].temp != -1; i++) {
			if (this->MaxTemp <= this->SmartLevels[i].temp - this->SmartLevels[i].hystDown && this->SmartLevels[i].fan < fanctrl) {
				newfanctrl = this->SmartLevels[i].fan;
				levelIndex = i;
				break;
			}
		}
	}

	// two fans on different levels, e.g. after a write that reached only one
	// of them: inside the hysteresis band put both on the level we work from
	if (newfanctrl == -1 && !this->FansAt(fanctrl))
		newfanctrl = fanctrl;

	// in disengaged mode the EC crawls up from its current duty, useless in an
	// emergency; run 7 regulated until the fan is spun up, then top out on 64
	// so the crawl only covers the last few hundred rpm
	if (newfanctrl == 64 && fanctrl != 64 && !this->FanSpunUp())
		newfanctrl = 7;

	if (newfanctrl != -1 && !this->FansAt(newfanctrl)) {
		this->SetFan("Smart", newfanctrl);
	}

	return;
}

//-------------------------------------------------------------------------
//  whether level 7 has spun the fan up far enough to hand over to 64
//-------------------------------------------------------------------------
bool FANCONTROL::FanSpunUp(void) {
	if (this->fan1speed >= 4000)
		return true;

	// some models top out below 4000 on level 7, an X395 at about 3900, so
	// hand over as well once the rpm stops rising. A reference older than
	// two cycles may predate a level change and is taken again.
	DWORD now = ::GetTickCount(), elapsed = now - this->rampTick;
	if (this->State.FanCtrl != 7 || elapsed > 2000 + 2000 * (DWORD)this->Cycle) {
		this->rampTick = now;
		this->rampSpeed = this->fan1speed;
		return false;
	}

	// the read right after a fan write comes too soon to show a change
	if (elapsed < 2000)
		return false;

	bool flat = (this->fan1speed - this->rampSpeed) * 1000 < 50 * (int)elapsed;
	this->rampTick = now;
	this->rampSpeed = this->fan1speed;

	if (flat) {
		char buf[64];
		sprintf_s(buf, sizeof(buf), "Level 7 tops out at %d rpm, handing over to 64", this->fan1speed);
		this->Trace(buf);
	}
	return flat;
}

//-------------------------------------------------------------------------
//  point the EC's fan registers at fan 1 or fan 2, caller holds the EC lock
//-------------------------------------------------------------------------
bool FANCONTROL::SelectFan(char fan) {
	// bit 0 of 0x31 picks the fan, the other bits are the firmware's
	if (this->SingleFan)
		return true;

	// a byte taken before OBF is the previous read's, and writing it back
	// would change the firmware's bits, so read once more before giving up
	char sel;
	bool ready = false;
	for (int i = 0; i < 2 && !ready; i++) {
		if (!this->ReadByteFromEC(TP_ECOFFSET_FAN_SWITCH, &sel, &ready))
			return false;
	}
	if (!ready)
		return false;

	char want = (char)((sel & 0xFE) | fan);
	if (want == sel)
		return true;

	return this->WriteByteToEC(TP_ECOFFSET_FAN_SWITCH, want);
}

//-------------------------------------------------------------------------
//  whether every fan was last read at this level
//-------------------------------------------------------------------------
bool FANCONTROL::FansAt(int fanctrl) {
	if (this->State.FanCtrl != fanctrl)
		return false;

	return this->SingleFan || this->State.Fan2Ctrl == fanctrl;
}

//-------------------------------------------------------------------------
//  set fan state via EC
//-------------------------------------------------------------------------
bool FANCONTROL::SetFan(const char* source, int fanctrl, bool final) {
	char obuf[256] = "",
		 obuf2[256],
		 datebuf[128];
	int ok = 0;
	char* p = obuf;

	if (g_clientMode)
		return false;

	if (this->FanBeepFreq && this->FanBeepDura)
		::Beep(this->FanBeepFreq, this->FanBeepDura);

	this->CurrentDateTimeLocalized(datebuf, sizeof(datebuf));

	p += sprintf_s(p, sizeof(obuf) - (p - obuf), "%s: Set fan control to 0x%02x, ", source, fanctrl);
	if (this->SmartLevels2[0].temp2 != 0 && strcmp(source, "Smart") == 0) // fix: was pointer compare
		p += sprintf_s(p, sizeof(obuf) - (p - obuf), "Mode %d, ", this->IndSmartLevel == 1 ? 2 : 1);
	p += sprintf_s(p, sizeof(obuf) - (p - obuf), "Result: ");

	if (this->ActiveMode && !this->FinalSeen) {
		if (!this->LockECAccess()) return false;

		// the command counts as done only when every fan was selected, written
		// and read back at the requested level in the same round; a step that
		// failed, or a value left over from an earlier read, confirms nothing
		bool confirmed = false;

		for (int i = 0; i < 5 && !confirmed; i++) {
			char fan1 = -1, fan2 = -1;
			bool ready1 = false, ready2 = false;

			bool fan1_ok = this->SelectFan(TP_ECVALUE_SELFAN1) && this->WriteByteToEC(TP_ECOFFSET_FAN, fanctrl);
			::Sleep(100);
			fan1_ok = fan1_ok && this->ReadByteFromEC(TP_ECOFFSET_FAN, &fan1, &ready1) && ready1;
			::Sleep(100);

			bool fan2_ok = true;
			if (!SingleFan) {
				fan2_ok = this->SelectFan(TP_ECVALUE_SELFAN2) && this->WriteByteToEC(TP_ECOFFSET_FAN, fanctrl);
				::Sleep(100);
				fan2_ok = fan2_ok && this->ReadByteFromEC(TP_ECOFFSET_FAN, &fan2, &ready2) && ready2;
				::Sleep(100);
			}
			else {
				fan2 = fan1;
			}

			if (fan1_ok)
				this->State.FanCtrl = fan1;
			if (fan2_ok && !SingleFan)
				this->State.Fan2Ctrl = fan2;

			confirmed = fan1_ok && fan2_ok && fan1 == (char)fanctrl && fan2 == (char)fanctrl;

			if (confirmed)
				p += sprintf_s(p, sizeof(obuf) - (p - obuf), "[i=%d] ", i);
			else if (i + 1 < 5)
				::Sleep(250);
		}

		this->FreeECAccess();

		if (confirmed) {
			p += sprintf_s(p, sizeof(obuf) - (p - obuf), "OK");
			ok = true;
			if (final)
				this->FinalSeen = true;
		}
		else {
			p += sprintf_s(p, sizeof(obuf) - (p - obuf), "FAILED!!");
			ok = false;
		}
	}
	else {
		p += sprintf_s(p, sizeof(obuf) - (p - obuf), "IGNORED!(passive mode)");
	}

	sprintf_s(obuf2, sizeof(obuf2), "%s   (%s)", obuf, datebuf);
	::SetDlgItemText(this->hwndDialog, 8113, obuf2);

	this->Trace(this->CurrentStatus);
	this->Trace(obuf);

	if (!final)
		::PostMessage(this->hwndDialog, WM__GETDATA, 0, 0);

	return ok;
}

bool FANCONTROL::SetHdw(const char* source, int hdwctrl, int HdwOffset, int AnyWayBit) {
	char obuf[256] = "",
		 obuf2[256],
		 datebuf[128],
		 newhdwctrl;
	int ok = 0;

	if (g_clientMode)
		return false;

	if (!this->LockECAccess()) return false;

	this->CurrentDateTimeLocalized(datebuf, sizeof(datebuf));

	for (int i = 0; i < 5; i++) {
		ok = this->ReadByteFromEC(HdwOffset, &newhdwctrl);
		if (newhdwctrl & hdwctrl) {
			ok = this->WriteByteToEC(HdwOffset, (newhdwctrl - hdwctrl) | AnyWayBit);
			hdwctrl = newhdwctrl - hdwctrl;
		}
		else {
			ok = this->WriteByteToEC(HdwOffset, (newhdwctrl + hdwctrl) | AnyWayBit);
			hdwctrl = newhdwctrl + hdwctrl;
		}

		ok = this->ReadByteFromEC(HdwOffset, &newhdwctrl);

		if (hdwctrl == newhdwctrl)
			break;

		::Sleep(300);
	}

	sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "%s: Set EC register 0x%02x to %d, ", source, HdwOffset, hdwctrl);
	sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "Result: ");

	if (hdwctrl == newhdwctrl) {
		sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "OK");
		ok = true;
	}
	else {
		sprintf_s(obuf + strlen(obuf), sizeof(obuf) - strlen(obuf), "COULD NOT SET HARDWARE STATE!!!!");
		ok = false;
	}


	// display result
	sprintf_s(obuf2, sizeof(obuf2), "%s   (%s)", obuf, datebuf);

	::SetDlgItemText(this->hwndDialog, 8113, obuf2);

	this->Trace(obuf);

	this->FreeECAccess();

	return ok;
}

//-------------------------------------------------------------------------
//  check two EC status samples for accpetable equivalence
//-------------------------------------------------------------------------
bool FANCONTROL::SampleMatch(FCSTATE* smp1, FCSTATE* smp2) {

	// match for identical fanctrl settings
	if (smp1->FanCtrl != smp2->FanCtrl) return false;
	if (smp1->Fan2Ctrl != smp2->Fan2Ctrl) return false;

	// insert any further match criteria here:
	// -----------------------
	//
	// if (......) ......
	//
	// -----------------------

	return true;
}

//-------------------------------------------------------------------------
//  lock access to the EC controller
//-------------------------------------------------------------------------
bool FANCONTROL::LockECAccess() {
	const int numTries = 10;
	const int sleepTicks = 100;

	for (int i = 0; i < numTries; i++) {
		bool abandoned = false;

		if (this->EcAccess.Lock(100, &abandoned)) {
			if (abandoned)
				this->Trace("EC mutex was left behind by an owner that exited, taking it over");
			return TRUE;
		}

		if (i + 1 < numTries) ::Sleep(sleepTicks);
	}

	this->Trace("Could not acquire mutex to read EC status");

	return false;
}

//-------------------------------------------------------------------------
//  relinquisch any lock access to the EC controller
//-------------------------------------------------------------------------
void FANCONTROL::FreeECAccess() {
	this->EcAccess.Unlock();
}

//-------------------------------------------------------------------------
//  read fan and temperatures from embedded controller
//-------------------------------------------------------------------------
// traced at 1, 2, 4, 8 ... so a slow EC does not flood the log
static bool PowerOfTwo(int n) {
	return (n & (n - 1)) == 0;
}

bool FANCONTROL::ReadEcStatus(FCSTATE* pfcstate) {
	FCSTATE sample1, sample2;
	const int numTries = 10;
	const int sleepTicks = 200;
	char buf[128];

	if (pfcstate == NULL) {
		this->Trace("ReadEcStatus: pfcstate is null");
		return false;
	}

	if (!this->LockECAccess()) return false;

	// reading from the EC seems to yield erratic results at times (probably
	// due to collision with other drivers reading from the port).  So try
	// up to ten times to read two samples which look ok and have matching
	// values, using the above match function

	for (int i = 0; i < numTries; i++) {
		const bool okSample1 = this->ReadEcRaw(&sample1);
		const bool okSample2 = this->ReadEcRaw(&sample2);

		if (okSample1 && okSample2 && this->SampleMatch(&sample1, &sample2)) {
			// a byte taken before the EC had set OBF is the previous byte over
			// again; keep the sample without one, and read on when both have one
			FCSTATE* pick = sample2.StaleOffset < 0 ? &sample2 : &sample1;
			FCSTATE* stale = sample2.StaleOffset < 0 ? &sample1 : &sample2;

			if (pick->StaleOffset < 0) {
				if (stale->StaleOffset >= 0) {
					this->StaleSamples++;
					if (PowerOfTwo(this->StaleSamples)) {
						sprintf_s(buf, sizeof(buf), "EC byte 0x%02X came before it was ready, using the other sample (%d so far)",
							stale->StaleOffset, this->StaleSamples);
						this->Trace(buf);
					}
				}
				memcpy(pfcstate, pick, sizeof(*pfcstate));
				this->FreeECAccess();
				return TRUE;
			}

			this->StalePairs++;
			if (PowerOfTwo(this->StalePairs)) {
				sprintf_s(buf, sizeof(buf), "both samples had a byte that came before it was ready, reading again (%d so far)",
					this->StalePairs);
				this->Trace(buf);
			}
		}

		if (i + 1 < numTries) ::Sleep(sleepTicks);
	}

	this->FreeECAccess();

	this->Trace("failed to read reliable status values from EC");

	return false;
}

//-------------------------------------------------------------------------
//  read one byte of a sample and remember if the EC had not set OBF yet
//-------------------------------------------------------------------------
bool FANCONTROL::ReadSampleByte(FCSTATE* pfcstate, int offset, char* pdata) {
	bool ready = true;

	if (!this->ReadByteFromEC(offset, pdata, &ready)) return false;

	if (!ready && pfcstate->StaleOffset < 0)
		pfcstate->StaleOffset = offset & 0xff;

	return true;
}

//-------------------------------------------------------------------------
//  read fan and temperatures from embedded controller
//-------------------------------------------------------------------------
bool FANCONTROL::ReadEcRaw(FCSTATE* pfcstate) {

	// At any point in time, a failure in "ReadByteFromEC" or "WriteByteToEC"
	// is a reason to abort the entire process and return "false" to indicate failure.
	// This process will be retried by the caller of this routine.

	pfcstate->FanCtrl = -1;
	pfcstate->Fan2Ctrl = -1;
	pfcstate->StaleOffset = -1;

	//
	// Fan 1 first
	//

	// Select 
	if (!SelectFan(TP_ECVALUE_SELFAN1)) {
		this->Trace("failed to select Fan 1 in EC");
		return false;
	}

	// Status Register, each fan has its own on two fan machines
	if (!ReadSampleByte(pfcstate, TP_ECOFFSET_FAN, &pfcstate->FanCtrl)) {
		this->Trace("failed to read status register from EC");
		return false;
	}

	// Lo
	if (!ReadSampleByte(pfcstate, TP_ECOFFSET_FANSPEED, &pfcstate->Fan1SpeedLo)) {
		this->Trace("failed to read FanSpeedLowByte 1 from EC");
		return false;
	}

	// Hi
	if (!ReadSampleByte(pfcstate, TP_ECOFFSET_FANSPEED + 1, &pfcstate->Fan1SpeedHi)) {
		this->Trace("failed to read FanSpeedHighByte 1 from EC");
		return false;
	}

	if (!SingleFan) {
		//
		// Fan 2 last
		//
		if (!SelectFan(TP_ECVALUE_SELFAN2)) {
			this->Trace("failed to select Fan 2 in EC");
			return false;
		}

		if (!ReadSampleByte(pfcstate, TP_ECOFFSET_FAN, &pfcstate->Fan2Ctrl)) {
			this->Trace("failed to read status register 2 from EC");
			return false;
		}

		// Lo
		if (!ReadSampleByte(pfcstate, TP_ECOFFSET_FANSPEED, &pfcstate->Fan2SpeedLo)) {
			this->Trace("failed to read FanSpeedLowByte 2 from EC");
			return false;
		}

		// Hi
		if (!ReadSampleByte(pfcstate, TP_ECOFFSET_FANSPEED + 1, &pfcstate->Fan2SpeedHi)) {
			this->Trace("failed to read FanSpeedHighByte 2 from EC");
			return false;
		}
	}
	else {
		pfcstate->Fan2Ctrl = pfcstate->FanCtrl;
		pfcstate->Fan2SpeedLo = pfcstate->Fan1SpeedLo;
		pfcstate->Fan2SpeedHi = pfcstate->Fan1SpeedHi;
	}

	// Get Sensors finally

	int i, idxtemp, ok = TRUE;

	memset(pfcstate->Sensors, 0, sizeof(pfcstate->Sensors));

	if (!this->UseTWR) {

		idxtemp = 0;

		for (i = 0; i < 8; i++) {    // temp sensors 0x78 - 0x7f
			pfcstate->SensorAddr[idxtemp] = TP_ECOFFSET_TEMP0 + i;

			pfcstate->SensorName[idxtemp] = this->gSensorNames[idxtemp];

			if (ReadSampleByte(pfcstate, TP_ECOFFSET_TEMP0 + i, &pfcstate->Sensors[idxtemp])) {
				if (this->ShowBiasedTemps)
					pfcstate->Sensors[idxtemp] = pfcstate->Sensors[idxtemp] - this->SensorOffset[idxtemp].offs;
			}
			else {
				this->Trace("failed to read a TEMP0 byte from EC");
				return false;
			}

			idxtemp++;
		}

		// from EC revision 3 on 0xC0 and up hold no temperatures, 0xC2 is the
		// power supply id; thinkpad_acpi skips them the same way
		if (this->EcRevision < 0 && !this->NoExtSensor) {
			char rev, buf[96];
			bool ready = true;

			// an unreadable revision counts as old, so it is tried only once;
			// a byte that came before the EC had it ready is read again next time
			if (!ReadByteFromEC(TP_ECOFFSET_FUNCREV, &rev, &ready)) rev = 0;

			if (ready) {
				this->EcRevision = (unsigned char)rev;
				sprintf_s(buf, sizeof(buf), "EC functional revision %d%s", this->EcRevision,
					this->EcRevision >= 3 ? ", 0xC0-0xC3 are not read as temperatures" : "");
				this->Trace(buf);
			}
		}

		const bool extSensors = !this->NoExtSensor && this->EcRevision < 3;

		for (i = 0; i < 4; i++) {    // temp sensors 0xC0 - 0xC4
			pfcstate->SensorAddr[idxtemp] = TP_ECOFFSET_TEMP1 + i;

			pfcstate->SensorName[idxtemp] = "n/a";

			if (extSensors) {
				pfcstate->SensorName[idxtemp] = this->gSensorNames[idxtemp];

				if (ReadSampleByte(pfcstate, TP_ECOFFSET_TEMP1 + i, &pfcstate->Sensors[idxtemp])) {
					if (this->ShowBiasedTemps)
						pfcstate->Sensors[idxtemp] = pfcstate->Sensors[idxtemp] - this->SensorOffset[idxtemp].offs;
				}
				else {
					this->Trace("failed to read a TEMP1 byte from EC");
					return false;
				}
			}

			idxtemp++;
		}
	}
	else {
		if (!PortAccess_AllowsPort(0x1610)) {
			this->Trace("UseTWR needs 0x1600-0x161f: keep LpcThinkpadEC.bin next to the program, use TVicPort or disable UseTWR");
			return false;
		}

		char data = -1;
		char dataOut[16] = { };
		int iOK = false;
		int iTimeout = 100;
		int iTimeoutBuf = 1000;
		int iTime = 0;
		int iTick = 10;
		int iNumTry = 0;

	retry:
		iNumTry++;

		if (iNumTry >= 3) {
			this->Trace("failed to read temps , EC is not ready for TWR");
			return false;
		}

		for (iTime = 0; iTime < iTimeoutBuf; iTime += iTick) {    // wait for ec ready
			data = (char)PortAccess_ReadByte(0x1604) & 0xff;                // or timeout iTimeoutBuf = 1000
			if (!data)                                            // ec is ready: ctrlprt = 0
				break;
			if (data & 0x50)                                    // some unrequested outputis waiting
				PortAccess_ReadByte(0x161f);                                // clear data output
			::Sleep(iTick);
		}

		PortAccess_WriteByte(0x1610, 0x20);                            // tell them we want to read
		data = (char)PortAccess_ReadByte(0x1604) & 0xff;
		if (!(data & 0x20))                                    // ec is not ready
			goto retry;

		for (int i = 1; i < 15; i++) {
			PortAccess_WriteByte(0x1610 + i, 0x00);
		}

		PortAccess_WriteByte(0x161f, 0x00);

		for (iTime = 0; iTime < iTimeoutBuf; iTime++) {            // wait for full buffers to clear
			data = (char)PortAccess_ReadByte(0x1604) & 0xff;                // or timeout iTimeoutBuf = 1000
			if (data == 0x50)
				break;
		}

		if (data != 0x50)
			goto retry;

		for (int i = 0; i < 16; i++) {
			dataOut[i] = (char)PortAccess_ReadByte(0x1610 + i) & 0xff;
		}

		pfcstate->SensorAddr[0] = 0x78;
		pfcstate->SensorName[0] = this->gSensorNames[0];
		pfcstate->Sensors[0] = dataOut[0];

		pfcstate->SensorAddr[1] = 0x79;
		pfcstate->SensorName[1] = this->gSensorNames[1];
		pfcstate->Sensors[1] = dataOut[1];

		pfcstate->SensorAddr[2] = 0x7a;
		pfcstate->SensorName[2] = this->gSensorNames[2];
		pfcstate->Sensors[2] = dataOut[2];

		pfcstate->SensorAddr[3] = 0x7b;
		pfcstate->SensorName[3] = this->gSensorNames[3];
		pfcstate->Sensors[3] = dataOut[3];

		pfcstate->SensorAddr[4] = 0x7c;
		pfcstate->SensorName[4] = this->gSensorNames[4];
		pfcstate->Sensors[4] = dataOut[4];

		pfcstate->SensorAddr[5] = 0x7d;
		pfcstate->SensorName[5] = this->gSensorNames[5];
		pfcstate->Sensors[5] = dataOut[6];

		pfcstate->SensorAddr[6] = 0x7e;
		pfcstate->SensorName[6] = this->gSensorNames[6];
		pfcstate->Sensors[6] = dataOut[8];

		pfcstate->SensorAddr[7] = 0x7f;
		pfcstate->SensorName[7] = this->gSensorNames[7];
		pfcstate->Sensors[7] = dataOut[9];

		pfcstate->SensorAddr[8] = 0xc0;
		pfcstate->SensorName[8] = this->gSensorNames[8];
		pfcstate->Sensors[8] = dataOut[10];

		pfcstate->SensorAddr[9] = 0xc1;
		pfcstate->SensorName[9] = this->gSensorNames[9];
		pfcstate->Sensors[9] = dataOut[11];

		pfcstate->SensorAddr[10] = 0xc2;
		pfcstate->SensorName[10] = this->gSensorNames[10];
		pfcstate->Sensors[10] = dataOut[12];

		pfcstate->SensorAddr[11] = 0xc3;
		pfcstate->SensorName[11] = this->gSensorNames[11];
		pfcstate->Sensors[11] = dataOut[13];
	}

	return ok;
}
