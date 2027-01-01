#ifdef _WIN32

#include <algorithm>
#include <cstdlib>

#include "windows.hxx"
#include "terminal.hxx"

#undef min
#undef max

namespace replxx {

static WORD ansi16_to_win_attr( uint8_t idx ) {
	WORD attr = 0;
	if ( idx & 1 ) attr |= FOREGROUND_RED;
	if ( idx & 2 ) attr |= FOREGROUND_GREEN;
	if ( idx & 4 ) attr |= FOREGROUND_BLUE;
	if ( idx & 8 ) attr |= FOREGROUND_INTENSITY;
	return attr;
}

static WORD rgb888_to_win_attr( uint8_t r, uint8_t g, uint8_t b ) {
	auto const range( std::minmax( { r, g, b } ) );
	int const low( range.first );
	int const high( range.second );
	int const delta( high - low );

	if ( high <= 64 ) {
		return 0;
	}

	// below 10% saturation
	if ( delta * 10 < high ) {
		// approximate the legacy console grayscale palette (0, 128, 192, 255)
		if ( high < 160 ) {
			return FOREGROUND_INTENSITY; // dark gray
		} else if ( high < 224 ) {
			return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE; // light gray
		}
		return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY; // white
	}

	int hue;
	if ( high == r ) {
		hue =   0 + 60 * ( static_cast<int>( g ) - b ) / delta;
	} else if ( high == g ) {
		hue = 120 + 60 * ( static_cast<int>( b ) - r ) / delta;
	} else {
		hue = 240 + 60 * ( static_cast<int>( r ) - g ) / delta;
	}
	if ( hue < 0 ) {
		hue += 360;
	}

	struct HueColor {
		int hue;
		WORD color;
	};
	static HueColor const colors[] = {
		{   0, FOREGROUND_RED },
		{  60, FOREGROUND_RED | FOREGROUND_GREEN },
		{ 120, FOREGROUND_GREEN },
		{ 180, FOREGROUND_GREEN | FOREGROUND_BLUE },
		{ 240, FOREGROUND_BLUE },
		{ 260, FOREGROUND_RED | FOREGROUND_BLUE }, // violet -> magenta
		{ 300, FOREGROUND_RED | FOREGROUND_BLUE }, // magenta
	};
	WORD color( 0 );
	int bestDistance( 360 );
	for ( HueColor const& candidate : colors ) {
		int distance( std::abs( hue - candidate.hue ) );
		distance = std::min( distance, 360 - distance );
		if ( distance < bestDistance ) {
			bestDistance = distance;
			color = candidate.color;
		}
	}
	return color | ( high >= 192 ? FOREGROUND_INTENSITY : 0 );
}

static WORD xterm256_to_win_attr( uint8_t idx ) {
	if ( idx < 16 ) {
		return ansi16_to_win_attr( idx );
	}

	uint8_t r, g, b;
	if ( idx < 232 ) {
		static uint8_t const cube[6] = { 0, 95, 135, 175, 215, 255 };
		int c = idx - 16;
		r = cube[c / 36];
		g = cube[( c / 6 ) % 6];
		b = cube[c % 6];
	} else {
		r = g = b = 8 + ( idx - 232 ) * 10;
	}

	return rgb888_to_win_attr( r, g, b );
}

WORD const WinAttributes::FG = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
WORD const WinAttributes::BG = BACKGROUND_RED | BACKGROUND_GREEN | BACKGROUND_BLUE | BACKGROUND_INTENSITY;

void WinAttributes::set_fg( WORD fg ) {
	_consoleAttr = ( _consoleAttr & ~FG ) | ( fg & FG );
}

void WinAttributes::set_bg( WORD bg ) {
	_consoleAttr = ( _consoleAttr & ~BG ) | ( bg & BG );
}

void WinAttributes::apply_basic_sgr( uint8_t code ) {
	if ( code == 0 ) { // RESET
		_consoleAttr = _defaultAttr;
		_bold = false;
	} else if ( code == 1 ) { // BOLD
		_bold = true;
	} else if ( code == 22 ) { // NO BOLD
		_bold = false;
	} else if ( code == 39 ) { // foreground default
		set_fg( _defaultAttr );
	} else if ( code == 49 ) { // background default
		set_bg( _defaultAttr );
	} else if ( ( code >= 30 ) && ( code <= 37 ) ) { // foreground
		set_fg( ansi16_to_win_attr( code - 30 ) );
	} else if ( ( code >= 90 ) && ( code <= 97 ) ) { // foreground bright
		set_fg( ansi16_to_win_attr( code - 90 + 8 ) );
	} else if ( ( code >= 40 ) && ( code <= 47 ) ) { // background
		set_bg( ansi16_to_win_attr( code - 40 ) << 4 );
	} else if ( ( code >= 100 ) && ( code <= 107 ) ) { // background bright
		set_bg( ansi16_to_win_attr( code - 100 + 8 ) << 4 );
	}
}

bool WinAttributes::apply_sgr( char const* p, char const* final ) {
	auto read_param = [&p, final]( uint8_t& param ) {
		if ( ( p >= final ) || ( *p == ';' ) ) {
			return false;
		}
		uint32_t value( 0 );
		for ( ; ( p < final ) && ( *p != ';' ); ++ p ) {
			if ( ( *p < '0' ) || ( *p > '9' ) ) {
				return false;
			}
			value = value * 10 + ( *p - '0' );
			if ( value > 255 ) {
				return false;
			}
		}
		param = static_cast<uint8_t>( value );
		++ p; // skip the separator or final 'm'
		return true;
	};

	while ( p <= final ) {
		if ( ( p == final ) || ( *p == ';' ) ) { // empty param -> reset
			apply_basic_sgr( 0 );
			++ p;
			continue;
		}
		uint8_t code;
		if ( ! read_param( code ) ) {
			return false;
		}
		if ( ( code != 38 ) && ( code != 48 ) ) {
			apply_basic_sgr( code );
			continue;
		}

		// extended color sequence
		uint8_t mode;
		if ( ! read_param( mode ) ) {
			return false;
		}
		WORD color;
		if ( mode == 5 ) {
			uint8_t index;
			if ( ! read_param( index ) ) {
				return false;
			}
			color = xterm256_to_win_attr( index );
		} else if ( mode == 2 ) {
			uint8_t r, g, b;
			if ( ! read_param( r ) || ! read_param( g ) || ! read_param( b ) ) {
				return false;
			}
			color = rgb888_to_win_attr( r, g, b );
		} else {
			return false;
		}
		if ( code == 38 ) {
			set_fg( color );
		} else {
			set_bg( color << 4 );
		}
	}
	return true;
}

static char const* HandleEsc( HANDLE out_, char const* p, char const* end ) {
	if ( p == end ) {
		return end;
	}
	if ( *p != '[' ) {
		return p + 1;
	}
	// CSI

	char const* seqStart( p + 1 );
	char const* seqFinal( seqStart );
	for ( ; seqFinal < end; ++ seqFinal ) {
		char c( *seqFinal );
		if ( ( c >= 0x40 ) && ( c <= 0x7E ) ) {
			break;
		}
	}

	if ( seqFinal == end ) {
		return end;
	}

	char const finalByte( *seqFinal );
	if ( finalByte == 'm' ) {
		// preserve default console attributes for reset
		static HANDLE console( INVALID_HANDLE_VALUE );
		static WinAttributes current;
		if ( console != out_ ) {
			CONSOLE_SCREEN_BUFFER_INFO info;
			if ( ! GetConsoleScreenBufferInfo( out_, &info ) ) {
				return nullptr;
			}
			current = { info.wAttributes, info.wAttributes, false };
			console = out_;
		}

		WinAttributes next( current );
		if ( ! next.apply_sgr( seqStart, seqFinal ) ) {
			// skip malformed sequence
			return seqFinal + 1;
		}
		WORD value( next._consoleAttr | ( next._bold ? FOREGROUND_INTENSITY : 0 ) );
		if ( ! SetConsoleTextAttribute( out_, value ) ) {
			return nullptr;
		}
		current = next;
	}
	// otherwise skip unsupported escape sequence

	return seqFinal + 1;
}

int win_write( HANDLE out_, bool autoEscape_, char const* str_, int size_ ) {
	int count( 0 );
	if ( tty::out ) {
		DWORD nWritten( 0 );
		if ( autoEscape_ ) {
			WriteConsoleA( out_, str_, size_, &nWritten, nullptr );
			count = nWritten;
		} else {
			char const* s( str_ );
			char const* e( str_ + size_ );
			while ( str_ < e ) {
				if ( *str_ == 27 ) {
					if ( s < str_ ) {
						int toWrite( static_cast<int>( str_ - s ) );
						WriteConsoleA( out_, s, static_cast<DWORD>( toWrite ), &nWritten, nullptr );
						count += nWritten;
						if ( static_cast<int>( nWritten ) != toWrite ) {
							s = str_ = nullptr;
							break;
						}
					}
					s = HandleEsc( out_, str_ + 1, e );
					if ( ! s ) {
						return -1;
					}
					int escaped( static_cast<int>( s - str_ ) );
					count += escaped;
					str_ = s;
				} else {
					++ str_;
				}
			}

			if ( s < str_ ) {
				WriteConsoleA( out_, s, static_cast<DWORD>( str_ - s ), &nWritten, nullptr );
				count += nWritten;
			}
		}
	} else {
		count = _write( 1, str_, size_ );
	}
	return ( count );
}

}

#endif

