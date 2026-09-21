# MetaFS Quick Start (extracted)

> Extracted from https://metafs.org/start.html — CC BY-SA 3.0, René K. Müller (2013–2019)

## 1. Create Volume & Mount

First prepare the mount point, an empty folder/directory:

```
% mkdir Alpha/
```

and then the magick shall begin:

```
% metafs alpha Alpha/
```

and from this moment on, volume **alpha** was created
(/var/lib/metafs/volumes/alpha) and appears under `Alpha/`.

Once you are finished playing with MetaFS call `metafs -u alpha` or
`metafs -u Alpha/` to unmount volume **alpha** again; `sudo umount Alpha/`
also works.

## 2. Enter MetaFS Mount

```
% cd Alpha/
```

and then populate your MetaFS at `Alpha/`:

```
% wget http://metafs.org/DL/sample-data.tar.gz
% tar xfvz sample-data.tar.gz
```

once data is in the MetaFS realm, all data is indexed within seconds (it may
take longer if large quantity of new data arrives), as next you can query the
indexed data.

## 3. Find Things

For example, list all files where 'sherlock' was found (.txt, .pdf, .odt, .doc
etc), by **default** in

*   name (filename),
*   title, author,
*   keywords & tags,
*   actual content aka full text search (**fts**), and
*   location

```
% mfind sherlock
name:
   The Memoirs of Sherlock Holmes by Arthur Conan Doyle.odt
fts:
   A Study in Scarlet (1886) Canon Doyle.pdf
   The Sign of the Four (raw).txt
   The Hound of the Baskervilles [Arthur Conan Doyle].txt
   The Memoirs of Sherlock Holmes by Arthur Conan Doyle.odt
   ...
```

You can also search using regular expression, and for a **particular key**:

```
% mfind -e 'name:Sherlock'
% mfind name:/sherlock/i
% mfind type:folder
% mfind 'mime:image/*'
% mfind mime:text/html
% mfind tags:red
```

List all items (e.g. photos) with near GPS location, **indirect** by naming the
next larger city:

```
% mfind location:Zurich
```

or **direct** with GPS coordinates:

```
% mfind location:lat=47.3,long=8.55
```

list all items (e.g. photos) of a certain location, defined with more
specifics like additional country (required to avoid ambiguities) and search
distance (common abbreviations supported: m, km, mi, ft, etc), the `-v` gives
more details:

```
% mfind -v location:Paris
lookup 'Paris' () -> lat=48.85341,long=2.3488
search at lat=48.85341,long=2.3488 with dist 10,000m
   Photos/837080_orig.jpg
        location: {
           city: Paris
           country: FR
           elevation: 42 m
           lat: 48.85341 deg
           long: 2.3488 deg
        }

% mfind -v location:city=Paris,country=US,dist=30mi
lookup 'Paris' (US) -> lat=33.66094,long=-95.55551
search at lat=33.66094,long=-95.55551 with dist 48,280.200000m
total 0 entry found (8ms 800us)
```

find black & white images (bw, or gray, monochrome, limited, full):

```
% mfind image.color.type:bw
```

or images with predominant red (or yellow, orange, cyan, green, blue, violet,
magenta, white, black, gray, transparent):

```
% mfind 'image.theme.red>50%'
```

or images with a certain width:

```
% mfind image.width:640..1024
```

or minimum of 5M pixels:

```
% mfind 'image.pixels>5M'
```

or simply get an overview of what kind of files (MIME type) reside on your
volume:

```
% mfind -H mime:
mime:
           text/html: ################(8456)
          image/jpeg: ############(1270)
           image/gif: #(139)
          text/plain: #(69)
         image/x-png: (40)
ication/octet-stream: (20)
     application/pdf: (5)
           audio/mp3: (5)
     application/zip: (4)
```

Due the richness of metadata extraction from common file formats, you can
search and find and sort accordingly as you can see - this is an extremely
powerful feature.

## 4. Adding Metadata

Further, you can manually add custom metadata as you like:

```
% mmeta --rating=10 AA.txt
      rating: 10

% mls -l AA.txt
AA.txt
       uid: c8b93ea21191343b49b8816d18a7f34f47c47aeb38e3512bf64cd9784f566f6b
      size: 15 bytes
      mime: text/plain
     ...
    rating: 10
   version: 1

% mfind 'rating>5'
rating:
   AA.txt
        rating: 10
   timings.txt
        rating: 7
```

or add a GPS location to an item, e.g. a photo like `DSC_00100.jpg` has no GPS
information whatsoever:

1.  we assign manually a city (and country if necessary if there is ambiguity)
2.  automatically lookup GPS coordinates, and use them as well (built-in
    Geonames permits this)

```
% mmeta -l --location.city=Denver DSC_00100.jpg
      location.city: Denver
      location.country: US
      location.lat: 39.7384972222222
      location.long: -104.987052777778
      location.elevation: 1576
```

of course you can assign the latitude/longitude GPS coordinates direct:

```
% mmeta --location.lat=39.7 --location.long=-104.9 DSC_00100.jpg
```

once the GPS location is set, we can query for it by simply mentioning a city:

```
% mfind -v location:Denver
searching term 'location:Denver'
lookup 'Denver' () -> lat=39.73915,long=-104.9847
search at lat=39.73915,long=-104.9847 with dist 10,000m
location:
   DSC_00100.jpg
     location: {
         dist: 8,461.21808343057 m
         lat: 39.7
         long: -104.9
     }
```

The `location.dist` is only calculated & displayed based on the lat/long
search point for this lookup (not stored in the metadata). Of course you can
change the default distance it should look, from 10km to whatever.

These are the basics of MetaFS. For the impatient, check Quick Reference, and
for more in-depth information consult the comprehensive MetaFS Handbook and
MetaFS Cookbook.
