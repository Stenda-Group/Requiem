#include "Identity.h"
#include "GameText.h"
#include "Log.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <vector>

namespace
{
    // The people of each place: common first and last names, none of a character of the game.
    struct Pool
    {
        std::vector<const char*> men, women, last;
    };

    const Pool& UnitedStates()
    {
        static const Pool pool{
            {"James", "John", "Robert", "Michael", "William", "David", "Richard", "Joseph", "Thomas", "Charles",
             "Christopher", "Daniel", "Matthew", "Anthony", "Mark", "Donald", "Steven", "Paul", "Andrew", "Joshua",
             "Kenneth", "Kevin", "Brian", "George", "Timothy", "Ronald", "Edward", "Jason", "Jeffrey", "Ryan",
             "Jacob", "Gary", "Nicholas", "Eric", "Jonathan", "Stephen", "Larry", "Justin", "Scott", "Brandon",
             "Benjamin", "Samuel", "Gregory", "Frank", "Raymond", "Patrick", "Jack", "Dennis", "Jerry", "Tyler",
             "Aaron", "Adam", "Henry", "Nathan", "Douglas", "Zachary", "Peter", "Kyle", "Walter", "Ethan",
             "Jeremy", "Harold", "Keith", "Christian", "Roger", "Gerald", "Carl", "Terry", "Sean", "Austin",
             "Arthur", "Lawrence", "Jesse", "Dylan", "Bryan", "Joe", "Billy", "Albert", "Willie", "Gabriel",
             "Alan", "Wayne", "Roy", "Ralph", "Randy", "Eugene", "Vincent", "Russell", "Louis", "Bobby",
             "Philip", "Johnny", "Earl", "Howard", "Glenn", "Clarence", "Marvin", "Leonard", "Dale", "Curtis"},
            {"Mary", "Patricia", "Jennifer", "Linda", "Elizabeth", "Barbara", "Susan", "Jessica", "Sarah", "Karen",
             "Nancy", "Lisa", "Betty", "Margaret", "Sandra", "Ashley", "Kimberly", "Emily", "Donna", "Michelle",
             "Dorothy", "Carol", "Amanda", "Melissa", "Deborah", "Stephanie", "Rebecca", "Sharon", "Laura", "Cynthia",
             "Kathleen", "Amy", "Shirley", "Angela", "Helen", "Anna", "Brenda", "Pamela", "Nicole", "Emma",
             "Samantha", "Katherine", "Christine", "Debra", "Rachel", "Catherine", "Carolyn", "Janet", "Ruth", "Maria",
             "Heather", "Diane", "Virginia", "Julie", "Joyce", "Victoria", "Kelly", "Christina", "Lauren", "Joan",
             "Evelyn", "Olivia", "Judith", "Megan", "Cheryl", "Martha", "Andrea", "Frances", "Hannah", "Jacqueline",
             "Ann", "Gloria", "Jean", "Kathryn", "Alice", "Teresa", "Sara", "Janice", "Doris", "Julia"},
            {"Smith", "Johnson", "Williams", "Brown", "Jones", "Garcia", "Miller", "Davis", "Rodriguez", "Martinez",
             "Hernandez", "Lopez", "Gonzalez", "Wilson", "Anderson", "Thomas", "Taylor", "Moore", "Martin", "Lee",
             "Perez", "Thompson", "White", "Harris", "Sanchez", "Clark", "Ramirez", "Lewis", "Robinson", "Walker",
             "Young", "Allen", "King", "Wright", "Scott", "Torres", "Nguyen", "Hill", "Flores", "Green",
             "Adams", "Nelson", "Baker", "Hall", "Rivera", "Campbell", "Mitchell", "Carter", "Roberts", "Gomez",
             "Phillips", "Evans", "Turner", "Diaz", "Parker", "Cruz", "Edwards", "Collins", "Reyes", "Stewart",
             "Morris", "Morales", "Murphy", "Cook", "Rogers", "Gutierrez", "Ortiz", "Morgan", "Cooper", "Peterson",
             "Bailey", "Reed", "Kelly", "Howard", "Ramos", "Kim", "Cox", "Ward", "Richardson", "Watson",
             "Brooks", "Chavez", "Wood", "Bennett", "Gray", "Mendoza", "Ruiz", "Hughes", "Price", "Alvarez",
             "Castillo", "Sanders", "Myers", "Long", "Ross", "Foster", "Jimenez", "Powell", "Jenkins", "Perry",
             "Russell", "Sullivan", "Bell", "Coleman", "Butler", "Henderson", "Barnes", "Fisher", "Vasquez", "Simmons",
             "Romero", "Patterson", "Graham", "Reynolds", "Griffin", "Wallace", "Moreno", "West", "Cole", "Hayes",
             "Bryant", "Herrera", "Gibson", "Ellis", "Medina", "Aguilar", "Stevens", "Murray", "Ford", "Castro",
             "Marshall", "Owens", "Harrison", "Fernandez", "Woods", "Wells", "Vargas", "Freeman", "Webb", "Tucker",
             "Guzman", "Burns", "Crawford", "Olson", "Simpson", "Porter", "Hunter", "Gordon", "Silva", "Shaw",
             "Snyder", "Mason", "Dixon", "Hunt", "Hicks", "Holmes", "Palmer", "Wagner", "Black", "Robertson",
             "Boyd", "Stone", "Salazar", "Fox", "Warren", "Mills", "Meyer", "Rice", "Schmidt", "Garza",
             "Daniels", "Ferguson", "Nichols", "Stephens", "Soto", "Weaver", "Ryan", "Gardner", "Payne", "Grant",
             "Dunn", "Spencer", "Hawkins", "Arnold", "Pierce", "Hansen", "Peters", "Santos", "Hart", "Bradley",
             "Knight", "Elliott", "Cunningham", "Duncan", "Armstrong", "Hudson", "Carroll", "Lane", "Riley", "Andrews"}};
        return pool;
    }

    const Pool& Chile()
    {
        static const Pool pool{
            {"Juan", "José", "Luis", "Carlos", "Jorge", "Francisco", "Pedro", "Miguel", "Sergio", "Patricio",
             "Cristián", "Rodrigo", "Andrés", "Felipe", "Gonzalo", "Ricardo", "Héctor", "Raúl", "Mario", "Víctor",
             "Óscar", "Claudio", "Mauricio", "Pablo", "Diego", "Javier", "Alejandro", "Eduardo", "Hernán", "Marcelo",
             "Roberto", "Alberto", "Ignacio", "Matías", "Sebastián", "Tomás", "Joaquín", "Nicolás", "Esteban", "Gabriel",
             "Arturo", "Ramón", "Enrique", "Fabián", "Alfredo", "Guillermo", "Germán", "Leonardo", "Rubén", "Iván",
             "Emilio", "Julio", "César", "Gustavo", "Marco", "Osvaldo", "Rolando", "Hugo", "Waldo", "Nelson"},
            {"María", "Ana", "Carmen", "Rosa", "Patricia", "Claudia", "Verónica", "Marcela", "Carolina", "Paula",
             "Francisca", "Valentina", "Camila", "Javiera", "Daniela", "Catalina", "Constanza", "Gabriela", "Andrea",
             "Lorena", "Paola", "Isabel", "Teresa", "Gloria", "Silvia", "Soledad", "Pilar", "Alejandra", "Natalia",
             "Macarena", "Beatriz", "Cecilia", "Mónica", "Ximena", "Sofía", "Antonia", "Josefa", "Elena", "Luisa"},
            {"González", "Muñoz", "Rojas", "Díaz", "Pérez", "Soto", "Contreras", "Silva", "Martínez", "Sepúlveda",
             "Morales", "Rodríguez", "López", "Fuentes", "Hernández", "Torres", "Araya", "Flores", "Espinoza",
             "Valenzuela", "Castillo", "Tapia", "Reyes", "Gutiérrez", "Castro", "Pizarro", "Álvarez", "Vásquez",
             "Sánchez", "Fernández", "Ramírez", "Carrasco", "Gómez", "Cortés", "Herrera", "Núñez", "Jara", "Vergara",
             "Rivera", "Figueroa", "Riquelme", "García", "Miranda", "Bravo", "Vera", "Molina", "Vega", "Campos",
             "Sandoval", "Orellana", "Cárdenas", "Olivares", "Alarcón", "Gallardo", "Ortiz", "Garrido", "Salazar",
             "Guzmán", "Henríquez", "Saavedra", "Navarro", "Aguilera", "Parra", "Romero", "Aravena", "Vargas", "Vidal",
             "Cáceres", "Yáñez", "Leiva", "Escobar", "Ruiz", "Valdés", "Salinas", "Zúñiga", "Peña", "Godoy", "Lagos",
             "Maldonado", "Bustos", "Medina", "Pino", "Palma", "Moreno", "Sanhueza", "Carvajal", "Navarrete",
             "Donoso", "Ibarra", "Poblete"}};
        return pool;
    }

    const Pool& France()
    {
        static const Pool pool{
            {"Jean", "Pierre", "Michel", "André", "Philippe", "Alain", "Jacques", "Bernard", "Claude", "Daniel",
             "François", "Patrick", "Nicolas", "Christophe", "Laurent", "Stéphane", "Frédéric", "Éric", "Olivier",
             "Thierry", "Pascal", "Sébastien", "David", "Didier", "Dominique", "Gérard", "Vincent", "Christian",
             "Bruno", "Thomas", "Guillaume", "Antoine", "Jérôme", "Mathieu", "Hervé", "Yves", "Gilles", "Serge", "Marc",
             "Denis", "Franck", "Arnaud", "Benoît", "Cédric", "Fabrice", "Lionel", "Ludovic", "Maxime", "Romain",
             "Alexandre", "Raphaël", "Luc", "Henri", "Louis", "Paul", "Georges", "Robert", "René", "Roger"},
            {"Marie", "Nathalie", "Isabelle", "Sylvie", "Catherine", "Françoise", "Martine", "Christine", "Monique",
             "Valérie", "Sandrine", "Stéphanie", "Véronique", "Sophie", "Céline", "Chantal", "Patricia", "Anne",
             "Brigitte", "Julie", "Nicole", "Aurélie", "Caroline", "Laurence", "Émilie", "Hélène", "Virginie",
             "Élodie", "Camille", "Claire", "Pauline", "Mathilde", "Juliette", "Louise", "Jeanne", "Colette",
             "Danielle", "Michèle", "Agnès", "Corinne", "Delphine", "Florence", "Géraldine", "Karine", "Mélanie"},
            {"Martin", "Bernard", "Thomas", "Petit", "Robert", "Richard", "Durand", "Dubois", "Moreau", "Laurent",
             "Simon", "Michel", "Lefebvre", "Leroy", "Roux", "David", "Bertrand", "Morel", "Fournier", "Girard",
             "Bonnet", "Dupont", "Lambert", "Fontaine", "Rousseau", "Vincent", "Muller", "Lefèvre", "Faure", "André",
             "Mercier", "Blanc", "Guérin", "Boyer", "Garnier", "Chevalier", "François", "Legrand", "Gauthier",
             "Perrin", "Robin", "Clément", "Morin", "Nicolas", "Henry", "Roussel", "Mathieu", "Gautier", "Masson",
             "Marchand", "Duval", "Denis", "Dumont", "Lemaire", "Noël", "Meyer", "Dufour", "Meunier", "Brun",
             "Blanchard", "Giraud", "Joly", "Rivière", "Lucas", "Brunet", "Gaillard", "Barbier", "Arnaud", "Gérard",
             "Roche", "Renard", "Schmitt", "Roy", "Leroux", "Colin", "Vidal", "Caron", "Picard", "Roger", "Fabre",
             "Aubert", "Lemoine", "Renaud", "Dumas", "Lacroix", "Olivier", "Philippe", "Bourgeois", "Benoît", "Rey",
             "Leclerc", "Rolland", "Guillaume", "Lecomte", "Dupuy", "Guillot", "Hubert", "Berger", "Carpentier",
             "Dupuis", "Moulin", "Deschamps", "Huet", "Vasseur", "Boucher", "Fleury", "Royer", "Klein", "Jacquet",
             "Poirier", "Marty", "Aubry", "Guyot", "Carré", "Renault", "Charpentier", "Ménard", "Maillard", "Baron",
             "Bertin", "Bailly", "Schneider", "Collet", "Léger", "Bouvier", "Prévost", "Millet", "Perrot", "Cousin",
             "Germain", "Breton", "Besson", "Langlois", "Rémy", "Pelletier", "Lévêque", "Perrier", "Leblanc", "Lebrun",
             "Marchal", "Weber", "Mallet", "Hamon", "Boulanger", "Monnier", "Michaud", "Guichard", "Gillet", "Poulain",
             "Tessier", "Chauvin", "Bouchet", "Lemaître", "Humbert", "Reynaud", "Perret", "Cordier", "Pichon",
             "Lejeune", "Gilbert", "Lamy", "Delaunay", "Pasquier", "Carlier", "Laporte"}};
        return pool;
    }

    const Pool& Gulf()
    {
        static const Pool pool{
            {"Ahmed", "Mohammed", "Ali", "Omar", "Khalid", "Hassan", "Hussein", "Youssef", "Ibrahim", "Abdullah",
             "Faisal", "Saeed", "Nasser", "Karim", "Rashid", "Hamza", "Majid", "Sami", "Walid", "Ziad", "Fahad",
             "Bilal", "Adel", "Jamal", "Mansour", "Nabil", "Salim", "Yasser", "Zayed", "Marwan"},
            {"Fatima", "Aisha", "Mariam", "Layla", "Noor", "Huda", "Salma", "Rania", "Yasmin", "Amira", "Dana",
             "Lina", "Sara", "Reem", "Hala"},
            {"Al-Mansouri", "Al-Hashimi", "Al-Farsi", "Al-Najjar", "Haddad", "Al-Amiri", "Al-Qasimi", "Al-Shamsi",
             "Saleh", "Al-Zahrani", "Al-Harbi", "Al-Otaibi", "Al-Ghamdi", "Al-Dosari", "Al-Mutairi", "Khoury",
             "Al-Rashid", "Al-Sayed", "Al-Hakim", "Al-Jaber", "Al-Masri", "Al-Tamimi", "Al-Kuwari", "Al-Marri",
             "Al-Suwaidi", "Al-Nuaimi", "Al-Mazrouei", "Al-Bakri", "Al-Hamadi", "Al-Balushi"}};
        return pool;
    }

    std::string Lower(std::string s)
    {
        for (char& c : s)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    // Where the mission takes place, and who wears what.
    const Pool& PoolOf(const std::string& mission, const std::string& suit)
    {
        if (Lower(suit).find("sheik") != std::string::npos)
            return Gulf();
        if (mission == "M01")
            return Chile();
        if (mission == "M03")
            return France();
        return UnitedStates();
    }

    // Female models and clothes say so in their names ("GuestFemale_02", "PartyGirlAssassin").
    bool LooksFemale(const std::string& path, const std::string& suit)
    {
        const std::string text = Lower(path + " " + suit);
        for (const char* word : {"female", "woman", "women", "girl", "lady", "wife", "bride", "maid", "waitress",
                                 "showgirl", "stripper", "actress", "mother", "daughter", "hostess", "widow"})
            if (text.find(word) != std::string::npos)
                return true;
        return false;
    }

    uint32_t Hash(const std::string& text)
    {
        uint32_t h = 2166136261u;
        for (const unsigned char c : text)
        {
            h ^= c;
            h *= 16777619u;
        }
        return h;
    }

    // UTF-8: does the text begin with a capital (Latin, accented or Cyrillic)?
    bool StartsWithCapital(const std::string& s)
    {
        if (s.empty())
            return false;
        const auto a = static_cast<unsigned char>(s[0]);
        const auto b = s.size() > 1 ? static_cast<unsigned char>(s[1]) : 0;
        if (a < 0x80)
            return a >= 'A' && a <= 'Z';
        if (a == 0xC3)
            return b >= 0x80 && b <= 0x9E && b != 0x97;
        if (a == 0xD0)
            return b >= 0x80 && b <= 0xAF;
        return false;
    }

    std::string Trim(std::string s)
    {
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
            s.pop_back();
        size_t start = 0;
        while (start < s.size() && (s[start] == ' ' || s[start] == '\t'))
            ++start;
        return s.substr(start);
    }

    // The name the briefing gives a target, in the game's language. The objective
    // ("Tuer Manuel Delgado") is the surer; when it names a role instead ("Tuer le marié") the
    // briefing's "who" names the man ("Buddy Muldoon"). An objective about a group ("Tuer tous
    // les Gators (0/6)") names no one in particular.
    std::string BriefingName(const std::string& mission, int target)
    {
        if (mission.empty() || target <= 0 || !GameText::Available())
            return {};
        // M04 briefs its suspects apart: its k-th objective of a target ("Identifier la
        // cible", "Temp") is the k-th of them.
        int rank = 0;
        std::string type;
        for (int i = 1; i <= target; ++i)
            if (GameText::Get((mission + "/MissionObjectives/" + std::to_string(i)).c_str(), "Type", type) && type == "T")
                ++rank;
        std::string base = mission + "/MissionObjectives/RehabTarget" + std::to_string(rank);
        if (rank == 0 || !GameText::Get(base.c_str(), "Type", type) || type != "T")
        {
            base = mission + "/MissionObjectives/" + std::to_string(target);
            if (!GameText::Get(base.c_str(), "Type", type) || type != "T")
                return {};
        }
        std::string objective, who, kill;
        GameText::Get(base.c_str(), "Objective", objective);
        GameText::Get(base.c_str(), "WhoOrWhat", who);
        GameText::Get("AllLevels/Actions", "ActionKill", kill);
        objective = Trim(objective);
        who = Trim(who);
        std::string named;
        if (!kill.empty() && objective.size() > kill.size() + 1 && objective.compare(0, kill.size(), kill) == 0 &&
            objective[kill.size()] == ' ')
            named = Trim(objective.substr(kill.size() + 1));
        if (named.find('(') != std::string::npos)
            return {};
        if (StartsWithCapital(named))
            return named;
        if (StartsWithCapital(who) && who != "None")
            return who;
        if (!named.empty()) // "le chef d'Alpha Zerox": a role is still the game's own words
        {
            if (named[0] >= 'a' && named[0] <= 'z')
                named[0] = char(named[0] - 'a' + 'A');
            return named;
        }
        return {};
    }

    struct Mission
    {
        std::string id;
        std::map<std::string, Identity::Info> byPath;
        std::map<std::string, std::string> takenBy; // name -> path
        std::map<int, std::string> briefed;         // target number -> the briefing's name ("" none)
    };
    std::mutex g_lock;
    Mission g_mission;
}

std::string Identity::TargetName(const std::string& mission, int n)
{
    return BriefingName(mission, n);
}

Identity::Info Identity::Of(const std::string& mission, const std::string& path, const std::string& suit, int target)
{
    std::lock_guard lock(g_lock);
    if (g_mission.id != mission)
        g_mission = Mission{mission};
    const auto known = g_mission.byPath.find(path);
    if (known != g_mission.byPath.end() && known->second.target == target)
        return known->second;

    Info info;
    info.target = target;
    info.female = LooksFemale(path, suit);
    if (target > 0)
    {
        auto briefed = g_mission.briefed.find(target);
        if (briefed == g_mission.briefed.end())
            briefed = g_mission.briefed.emplace(target, BriefingName(mission, target)).first;
        if (!briefed->second.empty())
        {
            info.name = briefed->second;
            info.fromGame = true;
        }
    }
    if (target > 0)
        Log::Write("Identity: %s target %d = %s (%s, %s)", mission.c_str(), target,
                   info.name.empty() ? "(no name in the briefing)" : info.name.c_str(), path.c_str(), suit.c_str());
    if (info.name.empty())
    {
        // Drawn from the mission and the actor's name: the same every time. Two people given
        // the same name: the second draws again.
        const Pool& pool = PoolOf(mission, suit);
        const std::vector<const char*>& first = info.female && !pool.women.empty() ? pool.women : pool.men;
        for (int attempt = 0; attempt < 16; ++attempt)
        {
            std::mt19937 random(Hash(mission + "|" + path + "|" + std::to_string(attempt)));
            const std::string name = std::string(first[random() % first.size()]) + " " + pool.last[random() % pool.last.size()];
            const auto taken = g_mission.takenBy.find(name);
            if (taken == g_mission.takenBy.end() || taken->second == path)
            {
                info.name = name;
                break;
            }
        }
    }
    g_mission.takenBy[info.name] = path;
    g_mission.byPath[path] = info;
    return info;
}
