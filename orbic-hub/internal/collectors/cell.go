package collectors

import (
	"context"
	"fmt"
	"os"
	"regexp"
	"strconv"
	"strings"
	"time"

	"rayscout/internal/model"
)

var (
	// Matches +COPS: 0,0,"Verizon Wireless",7  or numeric  +COPS: 0,2,"310260",7
	reCOPS = regexp.MustCompile(`\+COPS:\s*\d+,(\d+),"([^"]*)"(?:,(\d+))?`)
	// Matches +CEREG: 2,1,"1A2B","01234567",7  or  +CREG: 2,1,"1A2B","0123",2
	reREG = regexp.MustCompile(`\+CE?REG:\s*\d+,\d+,"([0-9a-fA-F]+)","([0-9a-fA-F]+)"(?:,(\d+))?`)
	// Matches +CSQ: 22,99
	reCSQ = regexp.MustCompile(`\+CSQ:\s*(\d+),`)
	// Matches Quectel/Qualcomm +QENG: "servingcell","NOCONN","LTE","FDD",311,480,1A2B3C4,123,...
	reQENG = regexp.MustCompile(`\+QENG:\s*"servingcell","[^"]*","([^"]+)","[^"]*",(\d+),(\d+),([0-9a-fA-F]+),(\d+)`)
	// Matches numeric PLMN (5 or 6 digits)
	rePLMN = regexp.MustCompile(`^\d{5,6}$`)
)

// Common US & international carrier name -> numeric PLMN fallback for WiGLE LTE CSV rows
// when a modem only reports alphanumeric +COPS names.
var carrierPLMNFallback = map[string][2]int{
	"t-mobile":        {310, 260},
	"tmobile":         {310, 260},
	"verizon":         {311, 480},
	"verizon wireless":{311, 480},
	"vzw":             {311, 480},
	"at&t":            {310, 410},
	"att":             {310, 410},
	"dish":            {313, 340},
	"us cellular":     {311, 580},
	"firstnet":        {313, 100},
	"rogers":          {302, 720},
	"bell":            {302, 610},
	"telus":           {302, 220},
}

// Candidate AT ports on Qualcomm MDM9207 / Orbic RC400L Linux.
// Note: We NEVER touch /dev/diag so EFF Rayhunter has exclusive baseband diag access.
var defaultATPorts = []string{
	"/dev/smd7",
	"/dev/smd11",
	"/dev/smd8",
	"/dev/smd0",
	"/dev/ttyUSB2",
	"/dev/ttyUSB1",
	"/dev/ttyHS0",
}

// CellCollector polls serving cell tower metadata via non-exclusive AT commands.
type CellCollector struct {
	Port     string
	Interval time.Duration
	OnObs    func(model.Observation)
}

func (c *CellCollector) Run(ctx context.Context) {
	if c.Interval <= 0 {
		c.Interval = 10 * time.Second
	}
	ports := c.candidatePorts()
	if len(ports) == 0 {
		return // Non-Orbic host or no AT port available; fail gracefully.
	}

	activePort := ""
	ticker := time.NewTicker(c.Interval)
	defer ticker.Stop()

	tryPoll := func() {
		if activePort != "" {
			if c.pollOnce(activePort) {
				return
			}
			activePort = "" // Re-probe if active port stopped responding
		}
		for _, p := range ports {
			if c.pollOnce(p) {
				activePort = p
				return
			}
		}
	}

	tryPoll()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			tryPoll()
		}
	}
}

func (c *CellCollector) candidatePorts() []string {
	if c.Port != "" {
		if _, err := os.Stat(c.Port); err == nil {
			return []string{c.Port}
		}
		return nil
	}
	var found []string
	for _, p := range defaultATPorts {
		if _, err := os.Stat(p); err == nil {
			found = append(found, p)
		}
	}
	return found
}

func (c *CellCollector) pollOnce(port string) bool {
	resp := sendATBatch(port, []string{
		"AT+CEREG=2",
		"AT+COPS=3,0",
		"AT+COPS?",
		"AT+COPS=3,2",
		"AT+COPS?",
		"AT+COPS=3,0",
		"AT+CEREG?",
		"AT+CREG?",
		"AT+CSQ",
	})
	if resp == "" {
		return false
	}
	if obs, ok := ParseATCellResponse(resp, time.Now().UTC()); ok {
		if c.OnObs != nil {
			c.OnObs(obs)
		}
		return true
	}
	return false
}

func sendATBatch(port string, cmds []string) string {
	f, err := os.OpenFile(port, os.O_RDWR, 0)
	if err != nil {
		return ""
	}
	defer f.Close()

	// Safety watchdog: close serial fd if a non-pollable SMD device stalls.
	done := make(chan struct{})
	defer close(done)
	go func() {
		select {
		case <-done:
		case <-time.After(3 * time.Second):
			_ = f.Close()
		}
	}()

	var out strings.Builder
	buf := make([]byte, 2048)

	for _, cmd := range cmds {
		_, err := f.WriteString(cmd + "\r\n")
		if err != nil {
			break
		}
		_ = f.SetReadDeadline(time.Now().Add(400 * time.Millisecond))
		n, _ := f.Read(buf)
		if n > 0 {
			out.Write(buf[:n])
		}
	}
	return out.String()
}

// ParseATCellResponse extracts WiGLE-compatible cellular tower info from AT command output.
func ParseATCellResponse(resp string, now time.Time) (model.Observation, bool) {
	obs := model.Observation{
		Type:      model.RadioLTE,
		AuthMode:  "LTE",
		RSSI:      -95,
		FirstSeen: now,
		LastSeen:  now,
		SeenCount: 1,
		Source:    "orbic_cell",
	}

	var operator string
	var act int = 7 // default E-UTRAN (LTE)
	var tacHex, cidHex string
	var mcc, mnc, pci int

	if m := reQENG.FindStringSubmatch(resp); m != nil {
		rat := strings.ToUpper(m[1])
		mcc, _ = strconv.Atoi(m[2])
		mnc, _ = strconv.Atoi(m[3])
		cidHex = m[4]
		pci, _ = strconv.Atoi(m[5])
		switch rat {
		case "GSM":
			obs.Type = model.RadioGSM
			obs.AuthMode = "GSM"
		case "WCDMA":
			obs.Type = model.RadioWCDMA
			obs.AuthMode = "WCDMA"
		case "NR5G-SA", "NR":
			obs.Type = model.RadioNR
			obs.AuthMode = "NR"
		default:
			obs.Type = model.RadioLTE
			obs.AuthMode = "LTE"
		}
	}

	for _, m := range reCOPS.FindAllStringSubmatch(resp, -1) {
		fmtCode := m[1]
		val := strings.TrimSpace(m[2])
		if fmtCode == "2" && rePLMN.MatchString(val) {
			// Numeric PLMN: first 3 digits = MCC, remaining 2-3 digits = MNC
			mcc, _ = strconv.Atoi(val[:3])
			mnc, _ = strconv.Atoi(val[3:])
		} else if val != "" && !rePLMN.MatchString(val) {
			operator = val
		}
		if len(m) > 3 && m[3] != "" {
			act, _ = strconv.Atoi(m[3])
		}
	}

	// Fallback: map known carrier names to MCC/MNC if modem only returned text name.
	if mcc == 0 && operator != "" {
		lowerOp := strings.ToLower(operator)
		for k, plmn := range carrierPLMNFallback {
			if strings.Contains(lowerOp, k) {
				mcc = plmn[0]
				mnc = plmn[1]
				break
			}
		}
	}

	if m := reREG.FindStringSubmatch(resp); m != nil {
		tacHex = m[1]
		cidHex = m[2]
		if len(m) > 3 && m[3] != "" {
			act, _ = strconv.Atoi(m[3])
		}
	}

	if cidHex == "" {
		return obs, false
	}

	tacVal, _ := strconv.ParseInt(tacHex, 16, 64)
	cidVal, _ := strconv.ParseInt(cidHex, 16, 64)

	// Map 3GPP AcT codes when QENG wasn't available.
	if mcc == 0 {
		switch act {
		case 0, 1, 3:
			obs.Type = model.RadioGSM
			obs.AuthMode = "GSM"
		case 2, 4, 5, 6:
			obs.Type = model.RadioWCDMA
			obs.AuthMode = "WCDMA"
		case 7:
			obs.Type = model.RadioLTE
			obs.AuthMode = "LTE"
		case 11, 12:
			obs.Type = model.RadioNR
			obs.AuthMode = "NR"
		}
	}

	if m := reCSQ.FindStringSubmatch(resp); m != nil {
		csq, _ := strconv.Atoi(m[1])
		if csq >= 0 && csq <= 31 {
			obs.RSSI = -113 + (csq * 2)
		}
	}
	obs.BestRSSI = obs.RSSI
	obs.CellMCC = mcc
	obs.CellMNC = mnc
	obs.CellTAC = int(tacVal)
	obs.CellCID = int(cidVal)
	obs.CellPCI = pci
	obs.Name = operator
	if obs.Name == "" {
		obs.Name = "CELL"
	}

	// WiGLE cellular ID format: MCCMNC_TAC_CID (e.g. 310260_33534_232)
	if mcc > 0 {
		obs.ID = fmt.Sprintf("%d%02d_%d_%d", mcc, mnc, tacVal, cidVal)
	} else {
		obs.ID = fmt.Sprintf("CELL_%d_%d", tacVal, cidVal)
	}
	return obs, true
}
