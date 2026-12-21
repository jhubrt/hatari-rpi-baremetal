//
// spsc.h : file sans verrou, un seul producteur et un seul consommateur
//
#ifndef _spsc_h
#define _spsc_h

// N : puissance de 2
template <typename T, unsigned N>
class CSpscQueue
{
	static_assert (N >= 2 && (N & (N - 1)) == 0, "N doit etre une puissance de 2");

public:
	// producteur ; false si la file est pleine
	bool Push (const T &rItem)
	{
		unsigned nHead = __atomic_load_n (&m_nHead, __ATOMIC_RELAXED);
		if (nHead - __atomic_load_n (&m_nTail, __ATOMIC_ACQUIRE) == N)
		{
			return false;
		}

		m_Items[nHead & (N - 1)] = rItem;
		__atomic_store_n (&m_nHead, nHead + 1, __ATOMIC_RELEASE);

		return true;
	}

	// producteur : places libres (au moins, le consommateur peut en libérer entre-temps)
	unsigned Free (void) const
	{
		return N - (__atomic_load_n (&m_nHead, __ATOMIC_RELAXED)
			    - __atomic_load_n (&m_nTail, __ATOMIC_ACQUIRE));
	}

	// consommateur ; false si la file est vide
	bool Pop (T *pItem)
	{
		unsigned nTail = __atomic_load_n (&m_nTail, __ATOMIC_RELAXED);
		if (nTail == __atomic_load_n (&m_nHead, __ATOMIC_ACQUIRE))
		{
			return false;
		}

		*pItem = m_Items[nTail & (N - 1)];
		__atomic_store_n (&m_nTail, nTail + 1, __ATOMIC_RELEASE);

		return true;
	}

private:
	alignas (64) unsigned m_nHead = 0;
	alignas (64) unsigned m_nTail = 0;
	alignas (64) T m_Items[N];
};

#endif
