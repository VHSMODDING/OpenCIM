# SPDX-License-Identifier: GPL-3.0-or-later
"""Render the clean regional siren bank. Requires Python 3 and NumPy."""
from pathlib import Path
import wave

import numpy as np

RATE = 44100
ROOT = Path(__file__).resolve().parents[1] / "content/opencim/sirens"
# Low and high spectral envelopes, fundamental through sixth harmonic.
# Relative levels estimated from short stationary sections, with a stronger
# fundamental and reduced upper partials for listening above a city.
PARIS = ((.56, .84, .93, .69, .14, .06), (.64, .70, .92, .23, .12, .04))
POLICE = ((.55, .28, .96, .54, .08, .05), (.57, .90, .76, .17, .11, .05))
BRASS = ((.89, .14, .12, .19, .41, .46), (1, .10, .15, .41, .13, .12))
DUTCH = ((.68, .68, .89, .34, .24, .12), (1, .33, .42, .27, .21, .09))
MEDIC = ((1, .54, .72, .35, .13, .05), (.77, .44, .54, .61, .19, .11))
PIPO = ((1, .02, .04, .01, 0, 0), (1, .03, .04, .01, 0, 0))
YELP = ((1, .52, .33, .13, .05, .01), (1, .24, .11, .04, .01, 0))
WAIL = ((1, .38, .20, .09, .04, .01), (1, .15, .08, .03, 0, 0))
ROTOR = ((.86, .73, .41, .28, .17, .12), (1, .47, .24, .14, .07, .03))

# Police, ambulance, fire. Frequencies in Hz, complete cycle in seconds.
BANK = {
    "france": ((435, 580, 60/55, PARIS), (420, 516, 3, MEDIC), (435, 488, 60/27, BRASS)),
    "germany": ((457, 610, 1.63, POLICE), (432, 576, 1.62, MEDIC), (384, 512, 3.55, BRASS)),
    "austria": ((430, 575, 2.4, POLICE), (400, 530, 1.5, MEDIC), (432, 576, 1.5, BRASS)),
    "netherlands": ((375, 500, 60/66, POLICE), (375, 500, 60/66, MEDIC), (375, 500, 60/66, DUTCH)),
    "japan": ((440, 870, 4, YELP), (770, 960, 1.3, PIPO), (320, 780, 4, ROTOR)),
    "england": ((770, 1610, 4.62, YELP), (830, 1730, 5.03, WAIL), (600, 900, 1, BRASS)),
    "finland": ((600, 1200, .55, YELP), (600, 1200, 4.5, WAIL), (590, 740, 2, DUTCH)),
    "russia": ((500, 1350, .65, YELP), (500, 1350, 3.5, WAIL), (400, 1000, 4.5, ROTOR)),
    "usa": ((690, 1690, .42, YELP), (760, 1570, 4.28, WAIL), (390, 1150, 6, ROTOR)),
}


def voice(phase, spectrum, position):
    signal = np.zeros_like(phase)
    for k, (low, high) in enumerate(zip(*spectrum), 1):
        # Stagger the partials to avoid concentrating all peaks at each attack.
        signal += (low + (high-low)*position) * np.sin(k*phase + .63*k*(k-1))
    return signal


def render(region, low, high, period, spectrum):
    cycles = int(np.ceil(4 / period))
    frames = round(RATE * cycles * period)
    if spectrum in (YELP, WAIL, ROTOR):
        u = np.arange(frames) * cycles / frames % 1
        crest = .45 if spectrum == ROTOR else .39
        ramp = np.minimum(u/crest, (1-u)/(1-crest))
        # Smooth reversals and a slower rate of climb near the crest.
        sweep = .5 - .5*np.cos(np.pi*ramp)
        hz = low + (high-low) * sweep**(.72 if spectrum == ROTOR else .88)
        turns = hz.sum() / RATE
        phase = np.cumsum(hz) * (2*np.pi*round(turns) / hz.sum())
        return voice(phase, spectrum, sweep) * (.79 + .21*sweep)

    air = spectrum in (BRASS, DUTCH)
    attack, decay = (.028, .075) if air else (.009, .043)
    triple = region == "france" and spectrum == MEDIC
    hold = .5 if triple else period/2
    t = np.arange(round((hold+attack)*RATE))/RATE
    rise = np.sin(np.minimum(t/attack, 1)*np.pi/2)**2
    tail = np.cos(np.clip((t-hold+decay-attack)/decay, 0, 1)*np.pi/2)**2
    signal = np.zeros(frames)
    for cycle in range(cycles):
        for note, hz in enumerate((low, high, low) if triple else (low, high)):
            start = round((cycle*period + note*hold)*RATE)
            # Independent attacks and decaying pressure, no glide between horns.
            pitch = hz * (1 - (.022 if air else .003)*np.exp(-t/attack))
            phase = np.cumsum(pitch) * (2*np.pi/RATE)
            tone = voice(phase, spectrum, note % 2)
            tone /= np.sqrt(np.mean(tone**2))
            signal[(start + np.arange(len(t))) % frames] += tone * rise * tail
    return signal


def write(path, signal):
    # No hard limiter. Match active levels while leaving space for the mix.
    rms = np.sqrt(np.mean(signal[signal != 0]**2))
    signal *= min(.33/rms, .72/np.max(np.abs(signal)))
    # Start near silence and append the interpolation guard used by Mixer.
    start = np.argmin(np.abs(signal[:RATE//50]))
    pcm = np.rint(np.roll(signal, -start)*32767).astype('<i2')
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), 'wb') as wav:
        wav.setparams((1, 2, RATE, 0, 'NONE', 'NONE'))
        wav.writeframes(pcm.tobytes() + pcm[:1].tobytes())


if __name__ == '__main__':
    for region, profiles in BANK.items():
        for service, profile in zip(('police', 'ambulance', 'fire'), profiles):
            write(ROOT / region / (service+'.wav'), render(region, *profile))
