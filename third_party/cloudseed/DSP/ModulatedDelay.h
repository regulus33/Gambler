/*
Copyright (c) 2024 Ghost Note Engineering Ltd

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
*/

#pragma once

#include "ModulatedDelay.h"
#include "Utils.h"
#include <stdint.h>

namespace Cloudseed
{
	class ModulatedDelay
	{
	private:

		static const int ModulationUpdateRate = 8;
		static const int DelayBufferSize = 48000 * 2; // Gambler: 2 s at 48 kHz (was 2 s at 192 kHz)

		float delayBuffer[DelayBufferSize] = { 0 };
		int writeIndex;
		int readIndexA;
		int readIndexB;
		uint64_t samplesProcessed;

		float modPhase;
		float gainA;
		float gainB;
		float glideDelay = -1;   // Gambler: two smoothing stages, SampleDelay -> glideDelay -> currentDelay
		float currentDelay = -1; // (see Update)

	public:
		int SampleDelay; // Gambler: the target; changes glide instead of jumping

		float ModAmount;
		float ModRate;

		ModulatedDelay()
		{
			writeIndex = 0;
			readIndexA = 0;
			readIndexB = 0;
			samplesProcessed = 0;

			modPhase = 0.01 + 0.98 * (std::rand() / (float)RAND_MAX);
			gainA = 0;
			gainB = 0;

			SampleDelay = 100;
			ModAmount = 0.0;
			ModRate = 0.0;

			Update();
		}

		void Process(float* input, float* output, int bufSize)
		{
			for (int i = 0; i < bufSize; i++)
			{
				// Gambler: while gliding to a new delay, update every sample so the read position
				// moves smoothly (every 8 samples left small steps that clicked).
				const bool gliding = currentDelay != (float)SampleDelay || glideDelay != (float)SampleDelay;
				if (samplesProcessed >= ModulationUpdateRate || (gliding && samplesProcessed > 0))
				{
					Update((int)samplesProcessed);
					samplesProcessed = 0;
				}

				delayBuffer[writeIndex] = input[i];
				output[i] = delayBuffer[readIndexA] * gainA + delayBuffer[readIndexB] * gainB;

				writeIndex++;
				readIndexA++;
				readIndexB++;
				if (writeIndex >= DelayBufferSize) writeIndex -= DelayBufferSize;
				if (readIndexA >= DelayBufferSize) readIndexA -= DelayBufferSize;
				if (readIndexB >= DelayBufferSize) readIndexB -= DelayBufferSize;
				samplesProcessed++;
			}
		}

		void ClearBuffers()
		{
			Utils::ZeroBuffer(delayBuffer, DelayBufferSize);
			glideDelay = currentDelay = (float)SampleDelay; // Gambler: nothing to glide through when empty
		}


	private:
		void Update(int samples = ModulationUpdateRate) // Gambler: samples since the last update
		{
			modPhase += ModRate * samples;
			if (modPhase > 1)
				modPhase = std::fmod(modPhase, 1.0);

			// Gambler: glide to a new delay instead of jumping to it, which clicked whenever the
			// reverb's size changed. Two one-pole stages (0.25 s each) so the read speed eases in
			// and out: a pitch bend, never a kink.
			if (currentDelay < 0)
				glideDelay = currentDelay = (float)SampleDelay;
			const float coef = 1.0f - std::exp(-(float)samples / (0.25f * 48000.0f));
			glideDelay += coef * ((float)SampleDelay - glideDelay);
			currentDelay += coef * (glideDelay - currentDelay);
			if (std::abs((float)SampleDelay - currentDelay) < 0.0005f && std::abs((float)SampleDelay - glideDelay) < 0.0005f)
				glideDelay = currentDelay = (float)SampleDelay;

			auto mod = std::sinf(modPhase * 2 * M_PI);
			auto totalDelay = currentDelay + ModAmount * mod;

			auto delayA = (int)totalDelay;
			auto delayB = (int)totalDelay + 1;

			auto partial = totalDelay - delayA;

			gainA = 1 - partial;
			gainB = partial;

			readIndexA = writeIndex - delayA;
			readIndexB = writeIndex - delayB;
			if (readIndexA < 0) readIndexA += DelayBufferSize;
			if (readIndexB < 0) readIndexB += DelayBufferSize;
		}
	};
}
