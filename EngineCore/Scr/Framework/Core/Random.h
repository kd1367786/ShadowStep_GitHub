#pragma once

class Random
{
public:
	Random() {
		std::random_device rd;
		rnd = std::mt19937_64(rd());
	}

	static long double GetRandom() { return static_cast<long double>(GetMT()()) / static_cast<long double>(std::mt19937_64::max()); }

	static int GetInt(int _min, int _max) {
		std::uniform_int_distribution range(_min, _max);
		return range(GetMT());
	}

	static float GetFloat(float _min, float _max) {
		std::uniform_real_distribution range(_min, _max);
		return range(GetMT());
	}
private:
	std::mt19937_64 rnd;

	static Random& Instance()
	{
		static Random instance;
		return instance;
	}

	static std::mt19937_64& GetMT() { return Random::Instance().rnd; }
};
