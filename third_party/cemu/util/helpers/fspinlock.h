#pragma once

// minimal but efficient non-recursive spinlock implementation

#include <atomic>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h> // _mm_pause (botw-recomp: needed outside Cemu's precompiled header)
#endif

class FSpinlock
{
public:
	bool is_locked() const
	{
		return m_lockBool.load(std::memory_order_relaxed);
	}

	// implement BasicLockable and Lockable
	void lock() const
	{
		while (true)
		{
			if (!m_lockBool.exchange(true, std::memory_order_acquire))
				break;
			while (m_lockBool.load(std::memory_order_relaxed)) 
                _mm_pause();
		}
	}

	bool try_lock() const
	{
		return !m_lockBool.exchange(true, std::memory_order_acquire);
	}

	void unlock() const
	{
		m_lockBool.store(false, std::memory_order_release);
	}

private:
	
	mutable std::atomic<bool> m_lockBool = false;
};
